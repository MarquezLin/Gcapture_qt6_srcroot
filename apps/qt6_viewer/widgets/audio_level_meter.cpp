#include "audio_level_meter.h"

#include <QEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace
{
constexpr float kMinDb = -60.0f;
constexpr float kYellowDb = -20.0f;
constexpr float kRedDb = -9.0f;
constexpr float kFallDbPerSec = 20.0f;
constexpr float kHoldFallDbPerSec = 20.0f;
constexpr qint64 kHoldMs = 1000;

// Compact: the control panel has no spare height at the default window size.
constexpr int kLabelWidth = 14;
constexpr int kBarHeight = 6;
constexpr int kBarGap = 3;
constexpr int kScaleGap = 2;

const QColor kGreen(0x3d, 0xdc, 0x84);
const QColor kYellow(0xff, 0xd8, 0x4a);
const QColor kRed(0xff, 0x4d, 0x4d);
const QColor kLabel(0x8f, 0xa6, 0xba);
const QColor kTick(0x2a, 0x43, 0x58);

float toDb(float amplitude)
{
    return amplitude > 0.0f ? 20.0f * std::log10(amplitude) : kMinDb;
}

QColor dimmed(const QColor &color)
{
    QColor c = color;
    c.setAlphaF(0.22);
    return c;
}
} // namespace

AudioLevelMeter::AudioLevelMeter(QWidget *parent)
    : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setToolTip(tr("Monitoring level per channel (post Balance and Volume). "
                  "Top bar is Left, bottom bar is Right."));
    clock_.start();
    reset();
}

void AudioLevelMeter::reset()
{
    lastUpdateMs_ = clock_.elapsed();
    bool changed = false;
    for (Channel &channel : channels_)
    {
        changed = changed || channel.levelDb != kMinDb || channel.holdDb != kMinDb;
        channel = {kMinDb, kMinDb, 0};
    }
    if (changed)
        update();
}

void AudioLevelMeter::advance(Channel &channel, float peakDb, float elapsedSec, qint64 nowMs)
{
    peakDb = std::max(peakDb, kMinDb);
    channel.levelDb = std::max(peakDb, channel.levelDb - kFallDbPerSec * elapsedSec);

    if (peakDb >= channel.holdDb)
    {
        channel.holdDb = peakDb;
        channel.holdSetMs = nowMs;
    }
    else if (nowMs - channel.holdSetMs > kHoldMs)
    {
        channel.holdDb = std::max(channel.levelDb, channel.holdDb - kHoldFallDbPerSec * elapsedSec);
    }
}

void AudioLevelMeter::setPeaks(float left, float right)
{
    const qint64 nowMs = clock_.elapsed();
    const float elapsedSec = static_cast<float>(nowMs - lastUpdateMs_) / 1000.0f;
    lastUpdateMs_ = nowMs;

    const Channel before[2] = {channels_[0], channels_[1]};
    advance(channels_[0], toDb(left), elapsedSec, nowMs);
    advance(channels_[1], toDb(right), elapsedSec, nowMs);

    for (int i = 0; i < 2; ++i)
    {
        if (channels_[i].levelDb != before[i].levelDb || channels_[i].holdDb != before[i].holdDb)
        {
            update();
            break;
        }
    }
}

QSize AudioLevelMeter::sizeHint() const
{
    return {220, minimumSizeHint().height()};
}

QSize AudioLevelMeter::minimumSizeHint() const
{
    QFont small = font();
    small.setPointSizeF(std::max(6.5, small.pointSizeF() - 1.5));
    const int scaleHeight = QFontMetrics(small).height();
    return {120, kBarHeight * 2 + kBarGap + kScaleGap + scaleHeight};
}

void AudioLevelMeter::changeEvent(QEvent *event)
{
    // The stylesheet sets the font after construction; the scale height depends on it.
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
        updateGeometry();
    QWidget::changeEvent(event);
}

void AudioLevelMeter::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);

    QFont small = font();
    small.setPointSizeF(std::max(6.5, small.pointSizeF() - 1.5));
    p.setFont(small);
    const QFontMetrics fm(small);
    QFont channelFont = font();
    channelFont.setPixelSize(kBarHeight + 3);
    channelFont.setBold(true);
    const QFontMetrics channelMetrics(channelFont);

    const bool active = isEnabled();
    const int barLeft = kLabelWidth;
    // Leave room so the "0" scale label is not clipped at the right edge.
    const int barWidth = std::max(1, width() - barLeft - fm.horizontalAdvance(QStringLiteral("0")) / 2 - 1);
    const auto xForDb = [&](float db)
    { return barLeft + static_cast<int>(std::lround((db - kMinDb) / -kMinDb * barWidth)); };

    const int xYellow = xForDb(kYellowDb);
    const int xRed = xForDb(kRedDb);
    const int xEnd = barLeft + barWidth;

    static const char *const kNames[2] = {"L", "R"};
    for (int i = 0; i < 2; ++i)
    {
        const int y = i * (kBarHeight + kBarGap);
        // Channel letter sized to the bar so L and R stay apart; centred on its bar.
        const QString name = QString::fromLatin1(kNames[i]);
        p.setFont(channelFont);
        const int textX = kLabelWidth - 4 - channelMetrics.horizontalAdvance(name);
        const int baseline = y + (kBarHeight + channelMetrics.capHeight() + 1) / 2;
        p.setPen(kLabel);
        p.drawText(textX, baseline, name);
        p.setFont(small);

        // Unlit zones.
        p.fillRect(QRect(barLeft, y, xYellow - barLeft, kBarHeight), dimmed(kGreen));
        p.fillRect(QRect(xYellow, y, xRed - xYellow, kBarHeight), dimmed(kYellow));
        p.fillRect(QRect(xRed, y, xEnd - xRed, kBarHeight), dimmed(kRed));

        if (!active)
            continue;

        // Lit portion up to the current level.
        const int xLevel = std::min(xForDb(channels_[i].levelDb), xEnd);
        if (xLevel > barLeft)
        {
            p.fillRect(QRect(barLeft, y, std::min(xLevel, xYellow) - barLeft, kBarHeight), kGreen);
            if (xLevel > xYellow)
                p.fillRect(QRect(xYellow, y, std::min(xLevel, xRed) - xYellow, kBarHeight), kYellow);
            if (xLevel > xRed)
                p.fillRect(QRect(xRed, y, xLevel - xRed, kBarHeight), kRed);
        }

        // Held peak tick.
        if (channels_[i].holdDb > kMinDb)
        {
            const float hold = channels_[i].holdDb;
            const int xHold = std::min(xForDb(hold), xEnd - 2);
            const QColor &color = hold >= kRedDb ? kRed : hold >= kYellowDb ? kYellow : kGreen;
            p.fillRect(QRect(xHold, y, 2, kBarHeight), color);
        }
    }

    // dB scale.
    const int scaleTop = 2 * kBarHeight + kBarGap + kScaleGap;
    p.setPen(kTick);
    for (int db = static_cast<int>(kMinDb); db <= 0; db += 5)
    {
        const int x = xForDb(static_cast<float>(db));
        p.drawLine(x, scaleTop - 2, x, scaleTop - (db % 10 == 0 ? 0 : 1));
    }
    p.setPen(kLabel);
    for (int db = static_cast<int>(kMinDb); db <= 0; db += 10)
    {
        const int x = xForDb(static_cast<float>(db));
        const QString text = QString::number(db);
        const int w = fm.horizontalAdvance(text);
        p.drawText(QRect(x - w / 2 - 1, scaleTop, w + 2, fm.height()), Qt::AlignCenter, text);
    }
}
