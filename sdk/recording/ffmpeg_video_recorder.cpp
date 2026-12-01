#include "ffmpeg_video_recorder.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <filesystem>
#include <chrono>
#include <cstdio>
#include <deque>
#include <future>
#include <limits>
#include <climits>

#ifdef CAPTURE_ENABLE_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersrc.h>
#include <libavfilter/buffersink.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#endif

namespace
{
#ifdef CAPTURE_ENABLE_FFMPEG
static std::string ffErr(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof(buf));
    return std::string(buf);
}

static void setErr(std::string *out, const std::string &msg)
{
    if (out)
        *out = msg;
}

static bool buildFilterGraph(AVFilterGraph *&graph, AVFilterContext *&source,
                             AVFilterContext *&sink, bool audio,
                             const std::string &args, const std::string &filters,
                             std::string *error)
{
    graph = avfilter_graph_alloc();
    if (!graph) { setErr(error, "Filter graph allocation failed"); return false; }
    graph->nb_threads = 1;
    const AVFilter *src = avfilter_get_by_name(audio ? "abuffer" : "buffer");
    const AVFilter *dst = avfilter_get_by_name(audio ? "abuffersink" : "buffersink");
    if (!src || !dst) { setErr(error, "Required FFmpeg buffer filters are unavailable"); return false; }
    int ret = avfilter_graph_create_filter(&source, src, "source", args.c_str(), nullptr, graph);
    if (ret >= 0) ret = avfilter_graph_create_filter(&sink, dst, "sink", nullptr, nullptr, graph);
    AVFilterInOut *inputs = avfilter_inout_alloc(), *outputs = avfilter_inout_alloc();
    if (ret >= 0 && (!inputs || !outputs)) ret = AVERROR(ENOMEM);
    if (ret >= 0)
    {
        inputs->name = av_strdup("out"); inputs->filter_ctx = sink; inputs->pad_idx = 0;
        outputs->name = av_strdup("in"); outputs->filter_ctx = source; outputs->pad_idx = 0;
        if (!inputs->name || !outputs->name) ret = AVERROR(ENOMEM);
        else ret = avfilter_graph_parse_ptr(graph, filters.c_str(), &inputs, &outputs, nullptr);
    }
    avfilter_inout_free(&inputs); avfilter_inout_free(&outputs);
    if (ret >= 0) ret = avfilter_graph_config(graph, nullptr);
    if (ret < 0) { setErr(error, "Filter graph initialization failed: " + ffErr(ret)); return false; }
    return true;
}

// This context belongs exclusively to the finalizer after a segment switch.
// Encoders and the new container remain owned by the recording worker.
static int finalizeContainer(AVFormatContext *fmt)
{
    const int trailer = av_write_trailer(fmt);
    const int ioError = fmt->pb ? fmt->pb->error : 0;
    const int closed = fmt->pb ? avio_closep(&fmt->pb) : 0;
    avformat_free_context(fmt);
    return trailer < 0 ? trailer : (ioError < 0 ? ioError : closed);
}

static const char *fmtName(FfmpegVideoPixelFormat fmt)
{
    switch (fmt)
    {
    case FfmpegVideoPixelFormat::Nv12: return "NV12";
    case FfmpegVideoPixelFormat::Yuy2: return "YUY2";
    case FfmpegVideoPixelFormat::Bgra32: return "BGRA32";
    case FfmpegVideoPixelFormat::P010: return "P010";
    case FfmpegVideoPixelFormat::Y210: return "Y210";
    case FfmpegVideoPixelFormat::V210: return "V210";
    case FfmpegVideoPixelFormat::R210: return "R210";
    default: return "UNKNOWN";
    }
}

static AVPixelFormat avInputFormat(FfmpegVideoPixelFormat fmt)
{
    switch (fmt)
    {
    case FfmpegVideoPixelFormat::Nv12: return AV_PIX_FMT_NV12;
    case FfmpegVideoPixelFormat::Yuy2: return AV_PIX_FMT_YUYV422;
    case FfmpegVideoPixelFormat::Bgra32:
        // DirectShow RGB32/ARGB32 samples arrive in little-endian BGRA byte order.
        return AV_PIX_FMT_BGRA;
    case FfmpegVideoPixelFormat::P010: return AV_PIX_FMT_P010LE;
    case FfmpegVideoPixelFormat::Y210: return AV_PIX_FMT_Y210LE;
    default: return AV_PIX_FMT_NONE;
    }
}

static bool supportedInput(FfmpegVideoPixelFormat fmt)
{
    return avInputFormat(fmt) != AV_PIX_FMT_NONE;
}

static bool wantsHevcMain10(FfmpegVideoPixelFormat fmt, bool force)
{
    return force || fmt == FfmpegVideoPixelFormat::P010 ||
           fmt == FfmpegVideoPixelFormat::Y210;
}

// Preference order. The Quick Sync encoders exist in every build but open only on
// PCs with Intel graphics, so open() tries each one and keeps the first that opens.
static const char *const *releaseEncoderNames(bool useHevc)
{
    static const char *const h264Encoders[] = {
        "h264_qsv",
        "libopenh264",
        nullptr,
    };
    static const char *const hevcEncoders[] = {
        "hevc_qsv",
        "libkvazaar",
        nullptr,
    };
    return useHevc ? hevcEncoders : h264Encoders;
}

static bool codecSupportsPixFmt(const AVCodec *codec, AVPixelFormat fmt)
{
    if (!codec || !codec->pix_fmts)
        return true;
    for (const AVPixelFormat *p = codec->pix_fmts; *p != AV_PIX_FMT_NONE; ++p)
    {
        if (*p == fmt)
            return true;
    }
    return false;
}

static bool codecNameEquals(const AVCodec *codec, const char *name)
{
    return codec && codec->name && std::strcmp(codec->name, name) == 0;
}

static const char *pixFmtName(AVPixelFormat fmt)
{
    const char *name = av_get_pix_fmt_name(fmt);
    return name ? name : "unknown";
}

static AVPixelFormat chooseOutputFormat(const AVCodec *codec, bool useHevc)
{
    static const AVPixelFormat hevcPrefs[] = {
        AV_PIX_FMT_YUV420P10LE,
        AV_PIX_FMT_P010LE,
        AV_PIX_FMT_YUV420P,
        AV_PIX_FMT_NV12,
        AV_PIX_FMT_NONE,
    };
    static const AVPixelFormat h264Prefs[] = {
        AV_PIX_FMT_YUV420P,
        AV_PIX_FMT_NV12,
        AV_PIX_FMT_NONE,
    };
    const AVPixelFormat *prefs = useHevc ? hevcPrefs : h264Prefs;
    for (const AVPixelFormat *p = prefs; *p != AV_PIX_FMT_NONE; ++p)
    {
        if (codecSupportsPixFmt(codec, *p))
            return *p;
    }
    return codec && codec->pix_fmts ? codec->pix_fmts[0] : (useHevc ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P);
}

static AVCodecContext *openVideoEncoder(const AVCodec *codec, const FfmpegVideoRecordConfig &cfg,
                                        bool useHevc, bool globalHeader, std::string *error)
{
    const char *name = codec->name ? codec->name : "unknown encoder";
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx)
    {
        setErr(error, std::string("avcodec_alloc_context3 failed for ") + name);
        return nullptr;
    }

    ctx->codec_id = codec->id;
    ctx->codec_type = AVMEDIA_TYPE_VIDEO;
    ctx->width = cfg.width;
    ctx->height = cfg.height;
    ctx->pix_fmt = chooseOutputFormat(codec, useHevc);
    ctx->time_base = AVRational{cfg.fps_den, cfg.fps_num};
    ctx->framerate = AVRational{cfg.fps_num, cfg.fps_den};
    ctx->bit_rate = static_cast<int64_t>(cfg.bitrate_kbps) * 1000;
    ctx->gop_size = std::max(1, cfg.fps_num / std::max(1, cfg.fps_den));
    ctx->max_b_frames = 0;

    if (globalHeader)
        ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    av_opt_set(ctx->priv_data, "preset", "veryfast", 0);
    if (useHevc)
    {
        av_opt_set(ctx->priv_data, "profile", "main10", 0);
        av_opt_set(ctx->priv_data, "x265-params", "repeat-headers=1", 0);
    }
    else
    {
        av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
    }

    const int ret = avcodec_open2(ctx, codec, nullptr);
    if (ret < 0)
    {
        setErr(error,
               std::string("avcodec_open2 failed for ") + name +
                   " output=" + pixFmtName(ctx->pix_fmt) +
                   " size=" + std::to_string(cfg.width) + "x" + std::to_string(cfg.height) +
                   " fps=" + std::to_string(cfg.fps_num) + "/" + std::to_string(cfg.fps_den) +
                   ": " + ffErr(ret));
        avcodec_free_context(&ctx);
        return nullptr;
    }
    return ctx;
}

static bool validateFrameView(const FfmpegVideoFrameView &view, AVPixelFormat srcFmt, std::string *error)
{
    if (view.width <= 0 || view.height <= 0 || (view.width & 1) || (view.height & 1))
    {
        setErr(error, "FFmpeg recorder requires even video size");
        return false;
    }

    if (srcFmt == AV_PIX_FMT_NV12 || srcFmt == AV_PIX_FMT_P010LE)
    {
        if (!view.data[0] || !view.data[1] || view.stride[0] <= 0 || view.stride[1] <= 0)
        {
            setErr(error, std::string("invalid ") + fmtName(view.format) + " frame");
            return false;
        }
        return true;
    }

    if (!view.data[0] || view.stride[0] <= 0)
    {
        setErr(error, std::string("invalid ") + fmtName(view.format) + " frame");
        return false;
    }
    return true;
}

static void configureColorSpace(SwsContext *sws, AVPixelFormat srcFmt)
{
    if (!sws)
        return;

    const bool srcIsRgb = srcFmt == AV_PIX_FMT_BGRA;
    const int srcRange = srcIsRgb ? 1 : 0;
    const int dstRange = 0;
    const int *coeff = sws_getCoefficients(SWS_CS_ITU709);
    sws_setColorspaceDetails(sws, coeff, srcRange, coeff, dstRange,
                             0, 1 << 16, 1 << 16);
}

static AVSampleFormat pcmSampleFormat(int bits)
{
    switch (bits)
    {
    case 8: return AV_SAMPLE_FMT_U8;
    case 16: return AV_SAMPLE_FMT_S16;
    case 32: return AV_SAMPLE_FMT_S32;
    default: return AV_SAMPLE_FMT_NONE;
    }
}
#endif
}

struct FfmpegVideoRecorder::Impl
{
#ifdef CAPTURE_ENABLE_FFMPEG
    AVFormatContext *fmt = nullptr;
    AVCodecContext *codec = nullptr;
    AVStream *stream = nullptr;
    AVPacket *pkt = nullptr;
    SwsContext *sws = nullptr;
    AVCodecContext *audioCodec = nullptr;
    AVStream *audioStream = nullptr;
    AVPacket *audioPkt = nullptr;
    AVFilterGraph *videoGraph = nullptr, *audioGraph = nullptr;
    AVFilterContext *videoSource = nullptr, *videoSink = nullptr;
    AVFilterContext *audioSource = nullptr, *audioSink = nullptr;
    int64_t nextAudioInputPts = 0;
    int64_t videoEndNs = AV_NOPTS_VALUE;
    std::chrono::steady_clock::time_point storageCheck{};
    bool headerWritten = false;
    // Stable codec time bases; container time bases change at each rollover.
    std::deque<AVPacket *> pendingVideo;
    std::deque<AVPacket *> pendingAudio;
    uint64_t pendingBytes = 0;
    // At most one old container may finish in the background.
    std::future<int> finalizer;
    std::string finalizingPath;
    int finalizationResult = 0;
#endif
};

int64_t ffmpegVideoPtsFromNanoseconds(uint64_t elapsedNs, int fpsNum, int fpsDen)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    if (fpsNum <= 0 || fpsDen <= 0 ||
        elapsedNs > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)()))
        return -1;
    return av_rescale_q(static_cast<int64_t>(elapsedNs),
                        AVRational{1, 1'000'000'000}, AVRational{fpsDen, fpsNum});
#else
    (void)elapsedNs; (void)fpsNum; (void)fpsDen;
    return -1;
#endif
}

FfmpegVideoRecorder::FfmpegVideoRecorder()
{
    impl_ = new Impl();
}

FfmpegVideoRecorder::~FfmpegVideoRecorder()
{
    close();
    delete impl_;
    impl_ = nullptr;
}

bool FfmpegVideoRecorder::open(const FfmpegVideoRecordConfig &cfg, std::string *error)
{
#ifndef CAPTURE_ENABLE_FFMPEG
    (void)cfg;
    if (error)
        *error = "FFmpeg support is not enabled. Set FFMPEG_ROOT and rebuild capture_ffmpeg_recorder.";
    return false;
#else
    close();
    if (cfg.path.empty() || cfg.width <= 0 || cfg.height <= 0 || cfg.fps_num <= 0 || cfg.fps_den <= 0)
    {
        setErr(error, "invalid FFmpeg recorder config");
        return false;
    }
    if ((cfg.width & 1) || (cfg.height & 1))
    {
        setErr(error, "FFmpeg recorder requires even video size");
        return false;
    }
    if (!supportedInput(cfg.input_format))
    {
        setErr(error, std::string("unsupported FFmpeg recorder input format: ") + fmtName(cfg.input_format));
        return false;
    }

    output_files_.clear();
    video_encoder_name_.clear();
    video_encoder_skipped_.clear();
    first_pts_ns_ = INT64_MAX;
    duration_ns_ = 0;
    last_end_ns_ = 0;
    cfg_ = cfg;
    // Check the loaded libraries too: ffmpeg.exe's configure line alone does
    // not prove that a deployed avfilter/avcodec DLL is from the same build.
    for (const char *license : {avcodec_license(), avformat_license(), avfilter_license(), swscale_license()})
    {
        if (!license || !std::strstr(license, "LGPL"))
        {
            setErr(error, "Release recording requires LGPL FFmpeg libraries (including avfilter)");
            return false;
        }
    }
    segment_index_ = 1;
    segment_payload_bytes_ = 0;
    segment_origin_ns_ = 0;
    impl_->storageCheck = {};
    if ((cfg.segment_bytes || cfg.segment_duration_ns) && !checkStorage(error))
        return false;
    const bool useHevc = !cfg.force_h264 && wantsHevcMain10(cfg.input_format, cfg.force_hevc_main10);

    int ret = avformat_alloc_output_context2(&impl_->fmt, nullptr, nullptr, cfg.path.c_str());
    if (ret < 0 || !impl_->fmt)
    {
        setErr(error, "avformat_alloc_output_context2 failed: " + ffErr(ret));
        close();
        return false;
    }

    impl_->stream = avformat_new_stream(impl_->fmt, nullptr);
    if (!impl_->stream)
    {
        setErr(error, "avformat_new_stream failed");
        close();
        return false;
    }

    const bool globalHeader = (impl_->fmt->oformat->flags & AVFMT_GLOBALHEADER) != 0;
    const AVCodec *codec = nullptr;
    std::string skipped;
    for (const char *const *name = releaseEncoderNames(useHevc); *name && !codec; ++name)
    {
        const AVCodec *candidate = avcodec_find_encoder_by_name(*name);
        if (!candidate)
            continue;
        std::string failure;
        impl_->codec = openVideoEncoder(candidate, cfg, useHevc, globalHeader, &failure);
        if (impl_->codec)
            codec = candidate;
        else
            skipped += (skipped.empty() ? "" : "; ") + failure;
    }
    if (!codec)
    {
        if (!skipped.empty())
            setErr(error, skipped);
        else
            setErr(error,
                   useHevc
                       ? "HEVC Main10 encoder not found. Install an LGPL shared FFmpeg build with hevc_qsv or libkvazaar."
                       : "H.264 encoder not found. Install an LGPL shared FFmpeg build with h264_qsv or libopenh264.");
        close();
        return false;
    }
    video_encoder_name_ = codec->name ? codec->name : "";
    video_encoder_skipped_ = skipped;

    ret = avcodec_parameters_from_context(impl_->stream->codecpar, impl_->codec);
    if (ret >= 0 && useHevc && impl_->stream && impl_->stream->codecpar)
    {
        // Prefer hvc1 sample entry for better compatibility with common MP4 players.
        impl_->stream->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    }
    if (ret < 0)
    {
        setErr(error, "avcodec_parameters_from_context failed: " + ffErr(ret));
        close();
        return false;
    }
    impl_->stream->time_base = impl_->codec->time_base;

    if (cfg.audio_enabled)
    {
        const AVSampleFormat inputFormat = pcmSampleFormat(cfg.audio_bits_per_sample);
        if (cfg.audio_sample_rate <= 0 || cfg.audio_channels <= 0 || inputFormat == AV_SAMPLE_FMT_NONE)
        {
            setErr(error, "invalid PCM audio recorder config");
            close();
            return false;
        }
        const AVCodec *audioEncoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (!audioEncoder)
        {
            setErr(error, "AAC encoder not found in FFmpeg build");
            close();
            return false;
        }
        impl_->audioStream = avformat_new_stream(impl_->fmt, nullptr);
        impl_->audioCodec = avcodec_alloc_context3(audioEncoder);
        if (!impl_->audioStream || !impl_->audioCodec)
        {
            setErr(error, "failed to allocate FFmpeg AAC stream");
            close();
            return false;
        }
        impl_->audioCodec->codec_type = AVMEDIA_TYPE_AUDIO;
        impl_->audioCodec->codec_id = AV_CODEC_ID_AAC;
        impl_->audioCodec->sample_rate = cfg.audio_sample_rate;
        impl_->audioCodec->time_base = AVRational{1, cfg.audio_sample_rate};
        impl_->audioCodec->bit_rate = static_cast<int64_t>(std::max(64, cfg.audio_bitrate_kbps)) * 1000;
        impl_->audioCodec->sample_fmt = audioEncoder->sample_fmts
                                           ? audioEncoder->sample_fmts[0]
                                           : AV_SAMPLE_FMT_FLTP;
        av_channel_layout_default(&impl_->audioCodec->ch_layout, cfg.audio_channels);
        if (impl_->fmt->oformat->flags & AVFMT_GLOBALHEADER)
            impl_->audioCodec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        ret = avcodec_open2(impl_->audioCodec, audioEncoder, nullptr);
        if (ret < 0)
        {
            setErr(error, "avcodec_open2 failed for AAC: " + ffErr(ret));
            close();
            return false;
        }
        ret = avcodec_parameters_from_context(impl_->audioStream->codecpar, impl_->audioCodec);
        if (ret < 0)
        {
            setErr(error, "AAC parameters failed: " + ffErr(ret));
            close();
            return false;
        }
        impl_->audioStream->time_base = impl_->audioCodec->time_base;


        impl_->audioPkt = av_packet_alloc();
        if (!impl_->audioPkt)
        {
            setErr(error, "failed to allocate AAC audio buffers");
            close();
            return false;
        }
    }

    if (!initializeFilters(error)) { close(); return false; }

    if (!(impl_->fmt->oformat->flags & AVFMT_NOFILE))
    {
        ret = avio_open(&impl_->fmt->pb, cfg.path.c_str(), AVIO_FLAG_WRITE);
        if (ret < 0)
        {
            setErr(error, "avio_open failed: " + ffErr(ret));
            close();
            return false;
        }
    }

    ret = avformat_write_header(impl_->fmt, nullptr);
    if (ret < 0)
    {
        setErr(error, "avformat_write_header failed: " + ffErr(ret));
        close();
        return false;
    }

    impl_->pkt = av_packet_alloc();
    if (!impl_->pkt)
    {
        setErr(error, "av_packet_alloc failed");
        close();
        return false;
    }

    impl_->headerWritten = true;
    output_files_.push_back(cfg.path);
    opened_ = true;
    return true;
#endif
}

bool FfmpegVideoRecorder::initializeFilters(std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    const std::string fps = std::to_string(cfg_.fps_num) + "/" + std::to_string(cfg_.fps_den);
    const std::string videoArgs = "video_size=" + std::to_string(cfg_.width) + "x" +
        std::to_string(cfg_.height) + ":pix_fmt=" + std::to_string(impl_->codec->pix_fmt) +
        ":time_base=1/1000000000:pixel_aspect=1/1:frame_rate=" + fps;
    // Keep the shared recording origin. Never reset each stream with STARTPTS.
    if (!buildFilterGraph(impl_->videoGraph, impl_->videoSource, impl_->videoSink, false,
        videoArgs, "fps=fps=" + fps + ":round=near:eof_action=pass", error)) return false;
    if (!cfg_.audio_enabled) return true;
    char layout[128]{};
    av_channel_layout_describe(&impl_->audioCodec->ch_layout, layout, sizeof(layout));
    const std::string rate = std::to_string(cfg_.audio_sample_rate);
    const std::string audioArgs = "time_base=1/" + rate + ":sample_rate=" + rate +
        ":sample_fmt=" + av_get_sample_fmt_name(pcmSampleFormat(cfg_.audio_bits_per_sample)) +
        ":channel_layout=" + layout;
    // FFmpeg owns soft drift correction and hard gap/overlap correction.
    // Preserve the original first PTS unless advancing audio requires trimming at zero.
    const int64_t offsetSamples = av_rescale_q(cfg_.audio_offset_ms,
        AVRational{1, 1000}, AVRational{1, cfg_.audio_sample_rate});
    // Apply the signed offset inside FFmpeg, preserving the input API's -1 sentinel.
    // Negative offsets trim samples before recording time zero through aresample.
    const std::string shift = cfg_.audio_offset_ms ?
        "asetpts=PTS+(" + std::to_string(offsetSamples) + ")," : "";
    const std::string trim = cfg_.audio_offset_ms < 0 ? ":first_pts=0" : "";
    const std::string filters = shift + "aresample=" + rate + ":async=" +
        std::to_string((std::max)(1, cfg_.audio_sample_rate / 200)) +
        ":min_comp=0.005:min_hard_comp=0.250:comp_duration=1" + trim + ",aformat=sample_fmts=" +
        av_get_sample_fmt_name(impl_->audioCodec->sample_fmt) + ":sample_rates=" + rate +
        ":channel_layouts=" + layout;
    if (!buildFilterGraph(impl_->audioGraph, impl_->audioSource, impl_->audioSink, true,
                          audioArgs, filters, error)) return false;
    // Let buffersink assemble codec-sized audio frames and pad the last one at EOF.
    av_buffersink_set_frame_size(impl_->audioSink,
        impl_->audioCodec->frame_size > 0 ? impl_->audioCodec->frame_size : 1024);
    return true;
#else
    (void)error; return false;
#endif
}

bool FfmpegVideoRecorder::drainFilter(bool audio, std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    AVFilterContext *sink = audio ? impl_->audioSink : impl_->videoSink;
    AVCodecContext *codec = audio ? impl_->audioCodec : impl_->codec;
    AVFrame *frame = av_frame_alloc();
    if (!frame) { setErr(error, "Filtered frame allocation failed"); return false; }
    int ret = 0;
    bool ok = true;
    while ((ret = av_buffersink_get_frame(sink, frame)) >= 0)
    {
        frame->pts = av_rescale_q(frame->pts, av_buffersink_get_time_base(sink), codec->time_base);
        // Input duration used the source time base; do not pass it unchanged to an encoder.
        if (!audio) frame->duration = 1;
        ok = encodeFrame(audio, frame, error);
        av_frame_unref(frame);
        if (!ok) break;
    }
    av_frame_free(&frame);
    if (ok && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF)
    {
        setErr(error, "Filter output failed: " + ffErr(ret)); return false;
    }
    return ok;
#else
    (void)audio; (void)error; return false;
#endif
}

bool FfmpegVideoRecorder::encodeFrame(bool audio, AVFrame *frame, std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    AVCodecContext *codec = audio ? impl_->audioCodec : impl_->codec;
    AVPacket *packet = audio ? impl_->audioPkt : impl_->pkt;
    int ret = avcodec_send_frame(codec, frame);
    if (ret < 0) { setErr(error, "Encoder input failed: " + ffErr(ret)); return false; }
    while ((ret = avcodec_receive_packet(codec, packet)) >= 0)
    {
        // writePacket may roll over the container; obtain its current stream
        // for every packet rather than retaining an old finalizer-owned stream.
        AVStream *stream = audio ? impl_->audioStream : impl_->stream;
        if (!audio && packet->duration <= 0) packet->duration = 1;
        av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
        packet->stream_index = stream->index;
        const bool ok = writePacket(audio, error);
        av_packet_unref(packet);
        if (!ok) return false;
    }
    if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF)
    {
        setErr(error, "Encoder output failed: " + ffErr(ret)); return false;
    }
    return true;
#else
    (void)audio; (void)frame; (void)error; return false;
#endif
}

bool FfmpegVideoRecorder::writeAudio(const uint8_t *data, size_t bytes,
                                     int64_t timelinePtsNs, std::string *error)
{
#ifndef CAPTURE_ENABLE_FFMPEG
    (void)data;
    (void)bytes;
    (void)timelinePtsNs;
    if (error)
        *error = "FFmpeg support is not enabled";
    return false;
#else
    if (!opened_ || !cfg_.audio_enabled || !impl_->audioSource)
    {
        setErr(error, "FFmpeg audio recorder is not open"); return false;
    }
    const int align = cfg_.audio_bits_per_sample / 8 * cfg_.audio_channels;
    if (!data || align <= 0 || !bytes || bytes % align || bytes / align > INT_MAX)
    {
        setErr(error, "invalid PCM packet for FFmpeg audio recorder"); return false;
    }
    AVFrame *frame = av_frame_alloc();
    if (!frame) { setErr(error, "PCM frame allocation failed"); return false; }
    frame->format = pcmSampleFormat(cfg_.audio_bits_per_sample);
    frame->sample_rate = cfg_.audio_sample_rate;
    frame->nb_samples = static_cast<int>(bytes / align);
    av_channel_layout_default(&frame->ch_layout, cfg_.audio_channels);
    frame->pts = timelinePtsNs >= 0 ? av_rescale_q(timelinePtsNs,
        AVRational{1, 1'000'000'000}, AVRational{1, cfg_.audio_sample_rate}) : impl_->nextAudioInputPts;
    // Bound malformed input before aresample could synthesize hours of silence.
    if (impl_->nextAudioInputPts && timelinePtsNs >= 0 &&
        frame->pts - impl_->nextAudioInputPts > static_cast<int64_t>(cfg_.audio_sample_rate) * 10)
    {
        av_frame_free(&frame);
        setErr(error, "Audio timestamp gap exceeds the recording recovery limit"); return false;
    }
    int ret = av_frame_get_buffer(frame, 0);
    if (ret >= 0)
    {
        std::memcpy(frame->data[0], data, bytes);
        impl_->nextAudioInputPts = frame->pts + frame->nb_samples;
        ret = av_buffersrc_add_frame_flags(impl_->audioSource, frame, AV_BUFFERSRC_FLAG_KEEP_REF);
    }
    av_frame_free(&frame);
    if (ret < 0) { setErr(error, "Audio filter input failed: " + ffErr(ret)); return false; }
    return drainFilter(true, error);
#endif
}


bool FfmpegVideoRecorder::writeFrame(const FfmpegVideoFrameView &view, std::string *error)
{
#ifndef CAPTURE_ENABLE_FFMPEG
    (void)view;
    if (error)
        *error = "FFmpeg support is not enabled";
    return false;
#else
    if (!opened_ || !impl_ || !impl_->codec || !impl_->fmt || !impl_->stream)
    {
        setErr(error, "FFmpeg recorder is not open");
        return false;
    }
    if (view.width != cfg_.width || view.height != cfg_.height || !supportedInput(view.format))
    {
        setErr(error, std::string("invalid frame for FFmpeg recorder: ") + fmtName(view.format));
        return false;
    }

    const AVPixelFormat srcFmt = avInputFormat(view.format);
    const AVPixelFormat dstFmt = impl_->codec->pix_fmt;
    if (!validateFrameView(view, srcFmt, error))
        return false;

    AVFrame *frame = av_frame_alloc();
    if (!frame)
    {
        setErr(error, "av_frame_alloc failed");
        return false;
    }
    frame->format = dstFmt;
    frame->width = cfg_.width;
    frame->height = cfg_.height;
    frame->pts = view.timeline_pts_ns >= 0 ? view.timeline_pts_ns : av_rescale_q(
        view.pts, impl_->codec->time_base, AVRational{1, 1'000'000'000});
    frame->duration = av_rescale_q(1, impl_->codec->time_base, AVRational{1, 1'000'000'000});
    impl_->videoEndNs = frame->pts + frame->duration;

    int ret = av_frame_get_buffer(frame, 32);
    if (ret < 0)
    {
        setErr(error, "av_frame_get_buffer failed: " + ffErr(ret));
        av_frame_free(&frame);
        return false;
    }

    ret = av_frame_make_writable(frame);
    if (ret < 0)
    {
        setErr(error, "av_frame_make_writable failed: " + ffErr(ret));
        av_frame_free(&frame);
        return false;
    }

    impl_->sws = sws_getCachedContext(impl_->sws,
                                      view.width, view.height, srcFmt,
                                      frame->width, frame->height, dstFmt,
                                      SWS_BILINEAR | SWS_ACCURATE_RND,
                                      nullptr, nullptr, nullptr);
    if (!impl_->sws)
    {
        setErr(error, std::string("sws_getCachedContext failed for ") + fmtName(view.format));
        av_frame_free(&frame);
        return false;
    }
    configureColorSpace(impl_->sws, srcFmt);

    const uint8_t *srcData[4] = {view.data[0], view.data[1], view.data[2], view.data[3]};
    int srcStride[4] = {view.stride[0], view.stride[1], view.stride[2], view.stride[3]};
    ret = sws_scale(impl_->sws, srcData, srcStride, 0, view.height, frame->data, frame->linesize);
    if (ret != view.height)
    {
        setErr(error, "sws_scale failed");
        av_frame_free(&frame);
        return false;
    }

    ret = av_buffersrc_add_frame_flags(impl_->videoSource, frame, AV_BUFFERSRC_FLAG_KEEP_REF);
    av_frame_free(&frame);
    if (ret < 0) { setErr(error, "Video filter input failed: " + ffErr(ret)); return false; }
    return drainFilter(false, error);
#endif
}


bool FfmpegVideoRecorder::checkStorage(std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    const auto now = std::chrono::steady_clock::now();
    if (impl_->storageCheck.time_since_epoch().count() != 0 &&
        now - impl_->storageCheck < std::chrono::seconds(1))
        return true;
    impl_->storageCheck = now;
    std::error_code ec;
    auto directory = std::filesystem::u8path(cfg_.path).parent_path();
    if (directory.empty()) directory = std::filesystem::current_path(ec);
    const auto space = std::filesystem::space(directory, ec);
    if (ec || space.available <= cfg_.reserve_free_bytes)
    {
        setErr(error, "Recording stopped before disk exhaustion (reserved space), or unable to query storage: " +
                      cfg_.path + (ec ? " | " + ec.message() : ""));
        return false;
    }
    return true;
#else
    (void)error;
    return false;
#endif
}

bool FfmpegVideoRecorder::nextSegment(int64_t originNs, std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    if (!finishPendingSegment(true, error)) return false;
    const auto original = std::filesystem::u8path(cfg_.path);
    char suffix[32]{};
    std::snprintf(suffix, sizeof(suffix), "_%03u", segment_index_ + 1);
    const auto path = original.parent_path() /
        std::filesystem::u8path(original.stem().u8string() + suffix + original.extension().u8string());
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (exists || ec)
    {
        setErr(error, "Cannot create recording segment (existing file or path error): " + path.u8string());
        return false;
    }
    // Prepare the new container without disturbing the old one on failure.
    AVFormatContext *next = nullptr;
    int ret = avformat_alloc_output_context2(&next, nullptr, nullptr, path.u8string().c_str());
    const auto discardNext = [&]() {
        if (!next) return;
        if (next->pb) avio_closep(&next->pb);
        avformat_free_context(next);
    };
    if (ret < 0 || !next)
    {
        discardNext();
        setErr(error, "Cannot allocate recording segment: " + path.u8string());
        return false;
    }
    AVStream *videoStream = avformat_new_stream(next, nullptr);
    if (!videoStream || avcodec_parameters_from_context(videoStream->codecpar, impl_->codec) < 0)
    {
        discardNext();
        setErr(error, "Cannot create video stream for recording segment");
        return false;
    }
    videoStream->time_base = impl_->codec->time_base;
    if (impl_->codec->codec_id == AV_CODEC_ID_HEVC)
        videoStream->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    AVStream *audioStream = nullptr;
    if (impl_->audioCodec)
    {
        audioStream = avformat_new_stream(next, nullptr);
        if (!audioStream || avcodec_parameters_from_context(audioStream->codecpar, impl_->audioCodec) < 0)
        {
            discardNext();
            setErr(error, "Cannot create audio stream for recording segment");
            return false;
        }
        audioStream->time_base = impl_->audioCodec->time_base;
    }
    ret = avio_open(&next->pb, path.u8string().c_str(), AVIO_FLAG_WRITE);
    if (ret >= 0) ret = avformat_write_header(next, nullptr);
    if (ret < 0)
    {
        discardNext();
        setErr(error, "Cannot open recording segment " + path.u8string() + ": " + ffErr(ret));
        return false;
    }
    output_files_.push_back(path.u8string());
    const std::string oldPath = impl_->fmt->url ? impl_->fmt->url : cfg_.path;
    AVFormatContext *old = impl_->fmt;
    impl_->fmt = next;
    impl_->stream = videoStream;
    impl_->audioStream = audioStream;
    segment_origin_ns_ = originNs;
    impl_->headerWritten = true;
    segment_payload_bytes_ = 0;
    ++segment_index_;
    impl_->finalizingPath = oldPath;
    try
    {
        impl_->finalizer = std::async(std::launch::async, [old]() { return finalizeContainer(old); });
    }
    catch (...)
    {
        // Thread creation failure must neither leak the old file nor abandon its trailer.
        impl_->finalizationResult = finalizeContainer(old);
    }
    if (!finishPendingSegment(false, error)) return false;
    return true;
#else
    (void)originNs; (void)error;
    return false;
#endif
}

bool FfmpegVideoRecorder::finishPendingSegment(bool wait, std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    if (impl_->finalizer.valid() &&
        (wait || impl_->finalizer.wait_for(std::chrono::seconds(0)) == std::future_status::ready))
        impl_->finalizationResult = impl_->finalizer.get();
    if (impl_->finalizationResult < 0)
    {
        setErr(error, "Recording segment finalization failed: " + ffErr(impl_->finalizationResult) +
                      " | " + impl_->finalizingPath);
        return false;
    }
#else
    (void)wait; (void)error;
#endif
    return true;
}

bool FfmpegVideoRecorder::writePacket(bool audio, std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    AVPacket *packet = audio ? impl_->audioPkt : impl_->pkt;
    if (!impl_->audioCodec || (!cfg_.segment_bytes && !cfg_.segment_duration_ns))
        return writeMuxPacket(audio, packet, error);

    // Wait for both streams before committing packets. In particular, audio
    // older than a rollover keyframe must still go into the old container.
    AVPacket *copy = av_packet_clone(packet);
    if (!copy)
    {
        setErr(error, "Cannot queue recording packet");
        return false;
    }
    const AVRational sourceBase = audio ? impl_->audioStream->time_base : impl_->stream->time_base;
    const AVRational codecBase = audio ? impl_->audioCodec->time_base : impl_->codec->time_base;
    av_packet_rescale_ts(copy, sourceBase, codecBase);
    auto &queue = audio ? impl_->pendingAudio : impl_->pendingVideo;
    queue.push_back(copy);
    impl_->pendingBytes += static_cast<uint64_t>(copy->size);
    if (!drainPackets(false, error)) return false;
    if (impl_->pendingBytes > 64ULL * 1024 * 1024 ||
        impl_->pendingVideo.size() + impl_->pendingAudio.size() > 4096)
    {
        setErr(error, "Recording stopped safely: audio/video packet interleave backlog exceeded its limit");
        return false;
    }
    return true;
#else
    (void)audio; (void)error;
    return false;
#endif
}

bool FfmpegVideoRecorder::drainPackets(bool force, std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    while ((!impl_->pendingVideo.empty() && !impl_->pendingAudio.empty()) ||
           (force && (!impl_->pendingVideo.empty() || !impl_->pendingAudio.empty())))
    {
        bool audio = impl_->pendingVideo.empty();
        if (!audio && !impl_->pendingAudio.empty())
        {
            const auto timestamp = [](const AVPacket *p) {
                return p->dts != AV_NOPTS_VALUE ? p->dts : p->pts;
            };
            audio = av_compare_ts(timestamp(impl_->pendingAudio.front()), impl_->audioCodec->time_base,
                                  timestamp(impl_->pendingVideo.front()), impl_->codec->time_base) < 0;
        }
        auto &queue = audio ? impl_->pendingAudio : impl_->pendingVideo;
        AVPacket *packet = queue.front();
        queue.pop_front();
        impl_->pendingBytes -= static_cast<uint64_t>(packet->size);
        const AVRational codecBase = audio ? impl_->audioCodec->time_base : impl_->codec->time_base;
        const AVRational muxBase = audio ? impl_->audioStream->time_base : impl_->stream->time_base;
        av_packet_rescale_ts(packet, codecBase, muxBase);
        const bool success = writeMuxPacket(audio, packet, error);
        av_packet_free(&packet);
        if (!success) return false;
    }
    return true;
#else
    (void)force; (void)error;
    return false;
#endif
}

bool FfmpegVideoRecorder::writeMuxPacket(bool audio, AVPacket *packet, std::string *error)
{
#ifdef CAPTURE_ENABLE_FFMPEG
    if (!closing_ && !finishPendingSegment(false, error)) return false;
    AVStream *stream = audio ? impl_->audioStream : impl_->stream;
    const AVRational packetTimeBase = stream->time_base;
    if ((cfg_.segment_bytes || cfg_.segment_duration_ns) && !closing_)
    {
        if (!checkStorage(error)) return false;
        const int64_t position = avio_tell(impl_->fmt->pb);
        const uint64_t used = (std::max)(segment_payload_bytes_,
            static_cast<uint64_t>((std::max)(int64_t{0}, position)));
        const int64_t packetTimestamp = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
        const int64_t packetTimestampNs = packetTimestamp == AV_NOPTS_VALUE
                                              ? AV_NOPTS_VALUE
                                              : av_rescale_q(packetTimestamp, packetTimeBase,
                                                             AVRational{1, 1'000'000'000});
        const bool durationReached = cfg_.segment_duration_ns && packetTimestampNs != AV_NOPTS_VALUE &&
                                     packetTimestampNs >= segment_origin_ns_ &&
                                     static_cast<uint64_t>(packetTimestampNs - segment_origin_ns_) >=
                                         cfg_.segment_duration_ns;
        // Leave 64 MiB for a GOP, interleaving, and the final MP4 index.
        const uint64_t margin = cfg_.segment_bytes
                                    ? (std::min<uint64_t>)(64ULL * 1024 * 1024, cfg_.segment_bytes / 4)
                                    : 0;
        const bool sizeReached = cfg_.segment_bytes && used >= cfg_.segment_bytes - margin;
        if (!audio && (packet->flags & AV_PKT_FLAG_KEY) && (durationReached || sizeReached))
        {
            if (packetTimestampNs == AV_NOPTS_VALUE || !nextSegment(packetTimestampNs, error))
                return false;
            stream = impl_->stream;
            av_packet_rescale_ts(packet, packetTimeBase, stream->time_base);
        }
        else if (cfg_.segment_bytes &&
                 used + static_cast<uint64_t>(packet->size) >= cfg_.segment_bytes - margin / 2)
        {
            setErr(error, "Recording stopped safely: segment limit reached without a video keyframe | " + cfg_.path);
            return false;
        }
    }
    // Measure the global presentation timeline before segment rebasing and before
    // the muxer consumes the packet. Ignore negative encoder priming at the start.
    const int64_t packetPts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
    const int64_t beginNs = packetPts == AV_NOPTS_VALUE ? AV_NOPTS_VALUE :
        av_rescale_q(packetPts, stream->time_base, AVRational{1, 1'000'000'000});
    const int64_t endNs = packetPts == AV_NOPTS_VALUE ? AV_NOPTS_VALUE :
        av_rescale_q(packetPts + (std::max)(int64_t{0}, packet->duration),
                     stream->time_base, AVRational{1, 1'000'000'000});
    const int64_t offset = av_rescale_q(segment_origin_ns_, AVRational{1, 1'000'000'000}, stream->time_base);
    if (packet->pts != AV_NOPTS_VALUE) packet->pts -= offset;
    if (packet->dts != AV_NOPTS_VALUE) packet->dts -= offset;
    packet->stream_index = stream->index;
    segment_payload_bytes_ += static_cast<uint64_t>(packet->size);
    const int ret = av_interleaved_write_frame(impl_->fmt, packet);
    if (ret < 0 || (impl_->fmt->pb && impl_->fmt->pb->error < 0))
    {
        setErr(error, "Recording write failed: " + ffErr(ret < 0 ? ret : impl_->fmt->pb->error) +
                      " | " + cfg_.path + " | segment " + std::to_string(segment_index_));
        return false;
    }
    if (beginNs != AV_NOPTS_VALUE && endNs > 0)
    {
        first_pts_ns_ = (std::min)(first_pts_ns_, (std::max)(int64_t{0}, beginNs));
        last_end_ns_ = (std::max)(last_end_ns_, endNs);
        duration_ns_ = static_cast<uint64_t>(last_end_ns_ - first_pts_ns_);
    }
    return true;
#else
    (void)audio; (void)packet; (void)error;
    return false;
#endif
}

void FfmpegVideoRecorder::close()
{
    close(nullptr);
}

bool FfmpegVideoRecorder::close(std::string *error)
{
    bool success = true;
    closing_ = true;
#ifdef CAPTURE_ENABLE_FFMPEG
    if (impl_ && impl_->codec && impl_->fmt && opened_ && impl_->headerWritten)
    {
        // Release fps lookahead and resampler delay before flushing the encoders.
        int filterRet = av_buffersrc_close(impl_->videoSource, impl_->videoEndNs, 0);
        if (filterRet < 0) { setErr(error, "Video filter EOF failed: " + ffErr(filterRet)); success = false; }
        else if (!drainFilter(false, error)) success = false;
        if (impl_->audioSource)
        {
            filterRet = av_buffersrc_add_frame_flags(impl_->audioSource, nullptr, 0);
            if (filterRet < 0) { setErr(error, "Audio filter EOF failed: " + ffErr(filterRet)); success = false; }
            else if (!drainFilter(true, error)) success = false;
        }
        if (!encodeFrame(false, nullptr, error)) success = false;
        if (impl_->audioCodec && !encodeFrame(true, nullptr, error)) success = false;
        if (!drainPackets(true, error)) success = false;
        const int trailerRet = av_write_trailer(impl_->fmt);
        if (trailerRet < 0)
        {
            setErr(error, "Recording trailer failed: " + ffErr(trailerRet) + " | " + cfg_.path);
            success = false;
        }
    }
    if (impl_)
    {
        // Stop/destruction waits for all files and reports asynchronous write failures.
        if (!finishPendingSegment(true, error)) success = false;
        impl_->finalizationResult = 0;
        impl_->finalizingPath.clear();
        for (auto &queue : {&impl_->pendingVideo, &impl_->pendingAudio})
        {
            for (AVPacket *packet : *queue) av_packet_free(&packet);
            queue->clear();
        }
        impl_->pendingBytes = 0;
        if (impl_->sws)
        {
            sws_freeContext(impl_->sws);
            impl_->sws = nullptr;
        }
        if (impl_->pkt)
            av_packet_free(&impl_->pkt);
        if (impl_->audioPkt)
            av_packet_free(&impl_->audioPkt);
        avfilter_graph_free(&impl_->videoGraph);
        avfilter_graph_free(&impl_->audioGraph);
        impl_->videoSource = impl_->videoSink = nullptr;
        impl_->audioSource = impl_->audioSink = nullptr;
        if (impl_->audioCodec)
            avcodec_free_context(&impl_->audioCodec);
        if (impl_->codec)
            avcodec_free_context(&impl_->codec);
        if (impl_->fmt)
        {
            if (!(impl_->fmt->oformat->flags & AVFMT_NOFILE) && impl_->fmt->pb)
            {
                const int closeRet = avio_closep(&impl_->fmt->pb);
                if (closeRet < 0)
                {
                    setErr(error, "Recording file close failed: " + ffErr(closeRet) + " | " + cfg_.path);
                    success = false;
                }
            }
            avformat_free_context(impl_->fmt);
            impl_->fmt = nullptr;
        }
        impl_->stream = nullptr;
        impl_->audioStream = nullptr;
        impl_->nextAudioInputPts = 0;
        impl_->videoEndNs = AV_NOPTS_VALUE;
        impl_->headerWritten = false;
    }
#endif
    opened_ = false;
    closing_ = false;
    return success;
}
