#include "rawinspectordialog.h"
#include "rawpreviewwidget.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QShortcut>
#include <QSpinBox>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <limits>
#endif

namespace
{
bool isTiff(const QFileInfo &file)
{
    const QString suffix = file.suffix().toLower();
    return suffix == QStringLiteral("tif") || suffix == QStringLiteral("tiff");
}

#ifdef Q_OS_WIN
QImage decodeTiff(const QString &path)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    GUID container{}, sourceFormat{};
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.toStdWString().c_str(), nullptr,
                                                  GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetContainerFormat(&container)) ||
        !IsEqualGUID(container, GUID_ContainerFormatTiff) ||
        FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(frame->GetPixelFormat(&sourceFormat)) ||
        FAILED(frame->GetSize(&width, &height)) || !width || !height)
        return {};

    ComPtr<IWICComponentInfo> component;
    ComPtr<IWICPixelFormatInfo> pixelInfo;
    UINT bits = 0, channels = 0;
    if (FAILED(factory->CreateComponentInfo(sourceFormat, &component)) ||
        FAILED(component.As(&pixelInfo)) ||
        FAILED(pixelInfo->GetBitsPerPixel(&bits)) ||
        FAILED(pixelInfo->GetChannelCount(&channels)) || !channels)
        return {};

    const bool gray16 = IsEqualGUID(sourceFormat, GUID_WICPixelFormat16bppGray);
    const bool highDepth = bits > 8 * channels;
    const auto format = gray16 ? QImage::Format_Grayscale16
                               : highDepth ? QImage::Format_RGBA64 : QImage::Format_ARGB32;
    if (width > unsigned(std::numeric_limits<int>::max()) ||
        quint64(width) * height > std::numeric_limits<UINT>::max() / (highDepth ? 8u : 4u))
        return {};

    QImage image(int(width), int(height), format);
    if (image.isNull())
        return {};

    ComPtr<IWICBitmapSource> source;
    if (gray16)
        frame.As(&source);
    else
    {
        ComPtr<IWICFormatConverter> converter;
        const GUID &target = highDepth ? GUID_WICPixelFormat64bppRGBA : GUID_WICPixelFormat32bppBGRA;
        if (FAILED(factory->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), target, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            return {};
        converter.As(&source);
    }
    if (!source || FAILED(source->CopyPixels(nullptr, UINT(image.bytesPerLine()),
                                             UINT(image.sizeInBytes()), image.bits())))
        return {};
    return image;
}
#endif

QImage loadTiff(const QString &path)
{
#ifdef Q_OS_WIN
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE)
        return {};
    const QImage image = decodeTiff(path);
    if (SUCCEEDED(hr))
        CoUninitialize();
    return image;
#else
    return QImage(path, "TIFF");
#endif
}
}

RawInspectorDialog::RawInspectorDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Pixel Inspector"));
    resize(1200, 780);

    auto *layout = new QVBoxLayout(this);
    auto *fileRow = new QHBoxLayout;
    fileLabel_ = new QLabel(this);
    fileLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fileLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    previousFileButton_ = new QPushButton(QStringLiteral("Previous"), this);
    nextFileButton_ = new QPushButton(QStringLiteral("Next"), this);
    auto *openFileButton = new QPushButton(QStringLiteral("Open File..."), this);
    fileRow->addWidget(fileLabel_, 1);
    fileRow->addWidget(previousFileButton_);
    fileRow->addWidget(nextFileButton_);
    fileRow->addWidget(openFileButton);
    layout->addLayout(fileRow);

    auto *formatRow = new QHBoxLayout;
    formatCombo_ = new QComboBox(this);
    formatCombo_->addItem(QStringLiteral("YUY2 (8-bit 4:2:2, Y0 U Y1 V)"), int(RawPixelFormat::Yuy2));
    formatCombo_->addItem(QStringLiteral("Y210 (10-bit 4:2:2)"), int(RawPixelFormat::Y210));
    formatCombo_->addItem(QStringLiteral("NV12 (8-bit 4:2:0, Y + UV)"), int(RawPixelFormat::Nv12));
    formatCombo_->addItem(QStringLiteral("BGRA8"), int(RawPixelFormat::Bgra8));
    formatCombo_->addItem(QStringLiteral("RGBA8"), int(RawPixelFormat::Rgba8));
    formatCombo_->addItem(QStringLiteral("ABGR2101010 / R10G10B10A2"), int(RawPixelFormat::Abgr2101010));
    widthSpin_ = new QSpinBox(this);
    heightSpin_ = new QSpinBox(this);
    strideSpin_ = new QSpinBox(this);
    for (QSpinBox *spin : {widthSpin_, heightSpin_, strideSpin_})
        spin->setRange(1, 1000000);
    widthSpin_->setValue(1920);
    heightSpin_->setValue(1080);
    strideSpin_->setValue(3840);
    hexCheck_ = new QCheckBox(QStringLiteral("Hex values"), this);
    reloadButton_ = new QPushButton(QStringLiteral("Load / Apply"), this);
    formatRow->addWidget(new QLabel(QStringLiteral("Format:"), this));
    formatRow->addWidget(formatCombo_, 1);
    formatRow->addWidget(new QLabel(QStringLiteral("Width:"), this));
    formatRow->addWidget(widthSpin_);
    formatRow->addWidget(new QLabel(QStringLiteral("Height:"), this));
    formatRow->addWidget(heightSpin_);
    formatRow->addWidget(new QLabel(QStringLiteral("Stride:"), this));
    formatRow->addWidget(strideSpin_);
    formatRow->addWidget(hexCheck_);
    formatRow->addWidget(reloadButton_);
    layout->addLayout(formatRow);

    viewer_ = new RawPreviewWidget(this);
    layout->addWidget(viewer_, 1);
    pixelLabel_ = new QLabel(QStringLiteral("Pixel: move cursor over image"), this);
    pixelLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pixelLabel_->setWordWrap(true);
    layout->addWidget(pixelLabel_);

    auto *bottom = new QHBoxLayout;
    zoomLabel_ = new QLabel(QStringLiteral("Zoom: 1.00x"), this);
    auto *reset = new QPushButton(QStringLiteral("Reset View"), this);
    reset->setToolTip(QStringLiteral("Fit the complete image to the window and reset panning."));
    auto *actualSize = new QPushButton(QStringLiteral("100%"), this);
    actualSize->setToolTip(QStringLiteral("Display at original pixel size and center the image."));
    auto *fullscreen = new QPushButton(QStringLiteral("Fullscreen (F11)"), this);
    fullscreen->setToolTip(QStringLiteral("Show only the image in fullscreen. F11 or Esc returns to the previous window."));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    bottom->addWidget(zoomLabel_);
    bottom->addWidget(reset);
    bottom->addWidget(actualSize);
    bottom->addWidget(fullscreen);
    bottom->addStretch();
    bottom->addWidget(buttons);
    layout->addLayout(bottom);

    connect(formatCombo_, &QComboBox::currentIndexChanged, this, &RawInspectorDialog::applyFormatDefaults);
    connect(widthSpin_, qOverload<int>(&QSpinBox::valueChanged), this, &RawInspectorDialog::applyFormatDefaults);
    connect(reloadButton_, &QPushButton::clicked, this, &RawInspectorDialog::loadCurrent);
    connect(openFileButton, &QPushButton::clicked, this, &RawInspectorDialog::chooseFile);
    connect(previousFileButton_, &QPushButton::clicked, this, [this]()
            { navigateFile(-1); });
    connect(nextFileButton_, &QPushButton::clicked, this, [this]()
            { navigateFile(1); });
    connect(hexCheck_, &QCheckBox::toggled, viewer_, &RawPreviewWidget::setHexadecimal);
    connect(viewer_, &RawPreviewWidget::pixelTextChanged, pixelLabel_, &QLabel::setText);
    connect(viewer_, &RawPreviewWidget::zoomChanged, this, [this](double zoom)
            { zoomLabel_->setText(QStringLiteral("Zoom: %1x").arg(zoom, 0, 'f', 2)); });
    connect(reset, &QPushButton::clicked, viewer_, &RawPreviewWidget::resetView);
    connect(actualSize, &QPushButton::clicked, viewer_, &RawPreviewWidget::actualSize);
    auto *fullscreenShortcut = new QShortcut(QKeySequence(Qt::Key_F11), this);
    auto *exitFullscreenShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    exitFullscreenShortcut->setEnabled(false);
    const QMargins windowedMargins = layout->contentsMargins();
    const int windowedSpacing = layout->spacing();
    const auto toggleFullscreen = [this, layout, fullscreen, exitFullscreenShortcut,
                                   windowedMargins, windowedSpacing]() {
        const bool entering = !isFullScreen();
        if (entering)
        {
            windowedState_ = windowState();
            windowedGeometry_ = geometry();
        }

        fullscreen->setText(entering ? QStringLiteral("Exit Fullscreen (F11)")
                                    : QStringLiteral("Fullscreen (F11)"));
        // All controls are direct children; the preview owns its native surface.
        for (QWidget *child : findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
            if (child != viewer_)
                child->setVisible(!entering);
        layout->setContentsMargins(entering ? QMargins() : windowedMargins);
        layout->setSpacing(entering ? 0 : windowedSpacing);
        if (entering)
            showFullScreen();
        else
        {
            setWindowState(windowedState_);
            if (!(windowedState_ & Qt::WindowMaximized))
                setGeometry(windowedGeometry_);
        }
        viewer_->setFocus();
        exitFullscreenShortcut->setEnabled(isFullScreen());
    };
    connect(fullscreen, &QPushButton::clicked, this, toggleFullscreen);
    connect(fullscreenShortcut, &QShortcut::activated, this, toggleFullscreen);
    connect(exitFullscreenShortcut, &QShortcut::activated, this, toggleFullscreen);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}
bool RawInspectorDialog::openFile(
    const QString &path)
{
    path_ =
        QFileInfo(path)
            .absoluteFilePath();

    fileLabel_->setText(path_);
    fileLabel_->setToolTip(path_);

    refreshFileNavigation();
    const bool tiff = isTiff(QFileInfo(path_));
    formatCombo_->setEnabled(!tiff);
    widthSpin_->setEnabled(!tiff);
    heightSpin_->setEnabled(!tiff);
    strideSpin_->setEnabled(!tiff);
    reloadButton_->setEnabled(!tiff);
    if (tiff)
    {
        frame_ = {};
        const QImage image = loadTiff(path_);
        viewer_->setTiffImage(image);
        if (image.isNull())
        {
            pixelLabel_->clear();
            QMessageBox::warning(this, tr("Pixel Inspector"),
                                 tr("Could not decode the first image in this TIFF file."));
            return false;
        }
        pixelLabel_->setText(tr("TIFF · %1 × %2").arg(image.width()).arg(image.height()));
        return true;
    }
    inferFromFileName(path_);

    loadCurrent();

    return frame_.isValid();
}

void RawInspectorDialog::chooseFile()
{
    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Open RAW or TIFF"),
        QFileInfo(path_).absolutePath(),
        QStringLiteral(
            "RAW and TIFF Files (*.raw *.tif *.tiff);;"
            "All Files (*.*)"));
    if (!path.isEmpty())
        openFile(path);
}

void RawInspectorDialog::navigateFile(int offset)
{
    const int target = currentFileIndex_ + offset;
    if (target >= 0 && target < siblingFiles_.size())
        openFile(siblingFiles_.at(target));
}

void RawInspectorDialog::refreshFileNavigation()
{
    siblingFiles_.clear();
    currentFileIndex_ = -1;

    const QFileInfo current(path_);
    const QFileInfoList entries = QDir(current.absolutePath()).entryInfoList(QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &entry : entries)
    {
        if (isTiff(current) ? !isTiff(entry)
                            : entry.suffix().compare(QStringLiteral("raw"), Qt::CaseInsensitive) != 0)
            continue;
        siblingFiles_.push_back(entry.absoluteFilePath());
        if (entry.absoluteFilePath().compare(current.absoluteFilePath(), Qt::CaseInsensitive) == 0)
            currentFileIndex_ = siblingFiles_.size() - 1;
    }

    previousFileButton_->setEnabled(currentFileIndex_ > 0);
    nextFileButton_->setEnabled(currentFileIndex_ >= 0 &&
                                currentFileIndex_ + 1 < siblingFiles_.size());
}

void RawInspectorDialog::inferFromFileName(const QString &path)
{
    const QString name = QFileInfo(path).fileName().toLower();
    RawPixelFormat format = RawPixelFormat::Yuy2;
    if (name.contains(QStringLiteral("y210")))
        format = RawPixelFormat::Y210;
    else if (name.contains(QStringLiteral("nv12")))
        format = RawPixelFormat::Nv12;
    else if (name.contains(QStringLiteral("rgb10a2")) ||
             name.contains(QStringLiteral("abgr2101010")) ||
             name.contains(QStringLiteral("r10g10b10a2")))
        format = RawPixelFormat::Abgr2101010;
    else if (name.contains(QStringLiteral("rgba8")))
        format = RawPixelFormat::Rgba8;
    else if (name.contains(QStringLiteral("bgra8")))
        format = RawPixelFormat::Bgra8;
    QFile sidecar(path + QStringLiteral(".json"));
    if (sidecar.open(QIODevice::ReadOnly))
    {
        const QJsonObject json = QJsonDocument::fromJson(sidecar.readAll()).object();
        const QString metadataFormat = json.value(QStringLiteral("pixelFormat")).toString().toLower();
        if (metadataFormat == QStringLiteral("y210"))
            format = RawPixelFormat::Y210;
        else if (metadataFormat == QStringLiteral("yuy2"))
            format = RawPixelFormat::Yuy2;
        else if (metadataFormat == QStringLiteral("nv12"))
            format = RawPixelFormat::Nv12;
        else if (metadataFormat == QStringLiteral("bgra8"))
            format = RawPixelFormat::Bgra8;
        else if (metadataFormat == QStringLiteral("rgba8"))
            format = RawPixelFormat::Rgba8;
        else if (metadataFormat == QStringLiteral("rgb10a2") ||
                 metadataFormat.contains(QStringLiteral("2101010")))
            format = RawPixelFormat::Abgr2101010;

        const QSignalBlocker blockFormat(formatCombo_);
        const QSignalBlocker blockWidth(widthSpin_);
        const int metadataIndex = formatCombo_->findData(int(format));
        if (metadataIndex >= 0)
            formatCombo_->setCurrentIndex(metadataIndex);
        if (json.value(QStringLiteral("width")).toInt() > 0)
            widthSpin_->setValue(json.value(QStringLiteral("width")).toInt());
        if (json.value(QStringLiteral("height")).toInt() > 0)
            heightSpin_->setValue(json.value(QStringLiteral("height")).toInt());
        const int metadataStride = json.value(QStringLiteral("strideBytes")).toInt();
        if (metadataStride > 0)
            strideSpin_->setValue(metadataStride);
        return;
    }

    const int idx = formatCombo_->findData(int(format));
    if (idx >= 0)
        formatCombo_->setCurrentIndex(idx);

    const qint64 size = QFileInfo(path).size();
    const QList<QSize> common = {{3840, 2160}, {2560, 1440}, {1920, 1080}, {1280, 720}, {720, 480}};
    for (const QSize &s : common)
    {
        qint64 expectedSize = 0;
        if (format == RawPixelFormat::Nv12)
            expectedSize = qint64(s.width()) * (s.height() + s.height() / 2);
        else
            expectedSize = qint64(s.width()) * s.height() *
                           (format == RawPixelFormat::Yuy2 ? 2 : 4);
        if (expectedSize == size)
        {
            widthSpin_->setValue(s.width());
            heightSpin_->setValue(s.height());
            break;
        }
    }
    applyFormatDefaults();
}

void RawInspectorDialog::applyFormatDefaults()
{
    const auto format = RawPixelFormat(formatCombo_->currentData().toInt());
    strideSpin_->setValue(RawFrame::minimumStride(widthSpin_->value(), format));
}

void RawInspectorDialog::loadCurrent()
{
    QString error;

    const auto format =
        RawPixelFormat(
            formatCombo_
                ->currentData()
                .toInt());

    if (!frame_.load(
            path_,
            widthSpin_->value(),
            heightSpin_->value(),
            strideSpin_->value(),
            format,
            &error))
    {
        viewer_->setFrame(nullptr);

        QMessageBox::warning(
            this,
            QStringLiteral(
                "Pixel Inspector"),
            error);

        return;
    }

    viewer_->setFrame(&frame_);

    pixelLabel_->setText(
        QStringLiteral(
            "%1 × %2, "
            "stride %3, "
            "%4 bytes")
            .arg(frame_.width)
            .arg(frame_.height)
            .arg(frame_.strideBytes)
            .arg(frame_.bytes.size()));
}
