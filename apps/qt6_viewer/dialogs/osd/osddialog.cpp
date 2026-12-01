#include "osddialog.h"
#include "gvfg/gvfg_source.h"
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSignalBlocker>
#include <QSaveFile>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>
#include <limits>

namespace {
constexpr int defaultFrameWidth = 1920;
constexpr int defaultFrameHeight = 1080;
constexpr int maximumCustomExportDimension = 8192;
enum ExportSizeMode { FitText, MatchVideo, Custom };
}

OsdDialog::OsdDialog(GvfgSource *source, QWidget *parent)
    : QDialog(parent), source_(source)
{
    setObjectName(QStringLiteral("gvfgOsdTool"));
    setWindowTitle(tr("GVFG OSD Tool"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    auto *layout = new QVBoxLayout(this);
    auto *refresh = new QPushButton(tr("Refresh installed fonts"), this);
    layout->addWidget(refresh);
    connect(refresh, &QPushButton::clicked, this, [this]() { refreshFonts(); });
    auto *tabs = new QTabWidget(this);
    layout->addWidget(tabs);
    for (uint32_t i = 0; i < controls_.size(); ++i)
    {
        auto &c = controls_[i];
        auto *page = new QWidget(tabs);
        page->setObjectName(QStringLiteral("gvfgOsdPage"));
        auto *pageLayout = new QVBoxLayout(page);
        auto *form = new QFormLayout;
        c.text = new QLineEdit(QStringLiteral("GVFG OSD %1").arg(i + 1), page);
        c.text->setMaxLength(static_cast<int>(GVFG_OSD_MAX_TEXT_CHARACTERS));
        c.text->setValidator(new QRegularExpressionValidator(
            QRegularExpression(QStringLiteral("[ -~]{1,%1}").arg(GVFG_OSD_MAX_TEXT_CHARACTERS)), c.text));
        c.font = new QComboBox(page);
        c.x = new QSpinBox(page);
        c.y = new QSpinBox(page);
        for (auto *position : {c.x, c.y})
            position->setRange(0, (std::numeric_limits<int>::max)());
        c.x->setValue(i == 1 ? 0 : 32);
        c.y->setValue(i == 1 ? 0 : 32);
        c.fontSize = new QSpinBox(page);
        c.fontSize->setRange(1, 512);
        c.fontSize->setValue(48);
        c.color = new QPushButton(page);
        updateColorButton(i);
        form->addRow(tr("English text"), c.text);
        form->addRow(tr("Font"), c.font);
        form->addRow(tr("Font size (px)"), c.fontSize);
        form->addRow(tr("X"), c.x);
        form->addRow(tr("Y"), c.y);
        form->addRow(tr("Color"), c.color);
        pageLayout->addLayout(form);
        c.bounds = new QLabel(page);
        c.bounds->setWordWrap(true);
        c.status = new QLabel(tr("Apply saves and shows this OSD. Settings and visibility survive Stop/Start."), page);
        c.status->setWordWrap(true);
        pageLayout->addWidget(c.bounds);
        pageLayout->addWidget(c.status);
        auto *actions = new QHBoxLayout;
        c.apply = new QPushButton(tr("Apply"), page);
        auto *show = new QPushButton(tr("Show"), page);
        auto *hide = new QPushButton(tr("Hide"), page);
        auto *clear = new QPushButton(tr("Clear"), page);
        for (auto *button : {c.apply, show, hide, clear}) actions->addWidget(button);
        pageLayout->addLayout(actions);
        tabs->addTab(page, tr("OSD %1").arg(i + 1));
        connect(c.color, &QPushButton::clicked, this, [this, i]() { chooseColor(i); });
        connect(c.apply, &QPushButton::clicked, this, [this, i]() { apply(i); });
        connect(show, &QPushButton::clicked, this, [this, i]() { setVisible(i, true); });
        connect(hide, &QPushButton::clicked, this, [this, i]() { setVisible(i, false); });
        connect(clear, &QPushButton::clicked, this, [this, i]() { this->clear(i); });
        connect(c.text, &QLineEdit::textChanged, this, [this, i]() { updatePlacement(i); });
        connect(c.font, &QComboBox::currentTextChanged, this, [this, i]() { updatePlacement(i); });
        connect(c.fontSize, &QSpinBox::valueChanged, this, [this, i]() { updatePlacement(i); });
        connect(c.text, &QLineEdit::textChanged, this, &OsdDialog::updateCustomExportLimits);
        connect(c.font, &QComboBox::currentTextChanged, this, &OsdDialog::updateCustomExportLimits);
        connect(c.fontSize, &QSpinBox::valueChanged, this, &OsdDialog::updateCustomExportLimits);
        connect(c.x, &QSpinBox::valueChanged, this, &OsdDialog::updateCustomExportLimits);
        connect(c.y, &QSpinBox::valueChanged, this, &OsdDialog::updateCustomExportLimits);
    }
    auto *sizeRow = new QHBoxLayout;
    sizeRow->addWidget(new QLabel(tr("Export size"), this));
    exportSizeMode_ = new QComboBox(this);
    exportSizeMode_->addItem(tr("Fit Text"), FitText);
    exportSizeMode_->addItem(tr("Match Video"), MatchVideo);
    exportSizeMode_->addItem(tr("Custom"), Custom);
    sizeRow->addWidget(exportSizeMode_);
    exportWidth_ = new QSpinBox(this);
    exportHeight_ = new QSpinBox(this);
    exportWidth_->setAccessibleName(tr("Export width"));
    exportHeight_->setAccessibleName(tr("Export height"));
    for (auto *dimension : {exportWidth_, exportHeight_})
    {
        dimension->setRange(1, maximumCustomExportDimension);
        dimension->setSuffix(tr(" px"));
        dimension->setEnabled(false);
    }
    exportWidth_->setValue(defaultFrameWidth);
    exportHeight_->setValue(defaultFrameHeight);
    sizeRow->addWidget(exportWidth_);
    sizeRow->addWidget(new QLabel(QStringLiteral("×"), this));
    sizeRow->addWidget(exportHeight_);
    layout->addLayout(sizeRow);
    connect(exportSizeMode_, &QComboBox::currentIndexChanged, this, [this]() {
        const bool custom = exportSizeMode_->currentData().toInt() == Custom;
        exportWidth_->setEnabled(custom);
        exportHeight_->setEnabled(custom);
        updateCustomExportLimits();
    });
    auto *exportRow = new QHBoxLayout;
    exportSlots_ = new QComboBox(this);
    exportSlots_->addItem(tr("Both OSDs"), 3);
    exportSlots_->addItem(tr("OSD 1 only"), 1);
    exportSlots_->addItem(tr("OSD 2 only"), 2);
    exportSlots_->setAccessibleName(tr("OSDs to export"));
    connect(exportSlots_, &QComboBox::currentIndexChanged, this, &OsdDialog::updateCustomExportLimits);
    exportRow->addWidget(exportSlots_);
    auto *exportBitmap = new QPushButton(tr("Export checkerboard BMP..."), this);
    exportBitmap->setToolTip(tr("Export the selected tabs' current settings. Blank text is omitted."));
    exportRow->addWidget(exportBitmap, 1);
    layout->addLayout(exportRow);
    connect(exportBitmap, &QPushButton::clicked, this, &OsdDialog::exportBmp);
    exportStatus_ = new QLabel(this);
    exportStatus_->setWordWrap(true);
    layout->addWidget(exportStatus_);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);
    layout->addWidget(buttons);
    if (source_)
    {
        connect(source_, &GvfgSource::osdFrameSizeChanged, this, [this]() {
            for (uint32_t i = 0; i < controls_.size(); ++i) updatePlacement(i);
        });
        connect(source_, &QObject::destroyed, this, [this]() {
            source_ = nullptr;
            for (uint32_t i = 0; i < controls_.size(); ++i) updatePlacement(i);
        });
    }
    setMinimumWidth(500);
    refreshFonts(true);
}

void OsdDialog::refreshFonts(bool initializePositions)
{
    gvfg_osd_font_list_t fonts{};
    const auto status = gvfg_get_osd_fonts(&fonts);
    for (uint32_t i = 0; i < controls_.size(); ++i)
    {
        auto &c = controls_[i];
        const QString previous = c.font->currentText();
        const QSignalBlocker blocker(c.font);
        c.font->clear();
        if (status == GVFG_OK)
            for (uint32_t n = 0; n < fonts.count; ++n)
                c.font->addItem(QString::fromUtf8(fonts.names[n]));
        const int previousIndex = c.font->findText(previous);
        const int arialIndex = c.font->findText(QStringLiteral("Arial"));
        c.font->setCurrentIndex(previousIndex >= 0 ? previousIndex : arialIndex >= 0 ? arialIndex : 0);
        if (status != GVFG_OK)
            c.status->setText(tr("Unable to load fonts: %1").arg(QString::fromUtf8(gvfg_strerror(status))));
        else if (!previous.isEmpty() && previousIndex < 0)
            c.status->setText(tr("The previous font is unavailable. A replacement was selected; apply to update this OSD."));
        updatePlacement(i, initializePositions && i == 1);
    }
    updateCustomExportLimits();
}

void OsdDialog::chooseColor(uint32_t index)
{
    auto &c = controls_[index];
    const QColor initial((c.colorRgb >> 16) & 0xffu, (c.colorRgb >> 8) & 0xffu, c.colorRgb & 0xffu);
    const QColor selected = QColorDialog::getColor(initial, this, tr("OSD Color"));
    if (!selected.isValid()) return;
    c.colorRgb = (static_cast<uint32_t>(selected.red()) << 16) |
                (static_cast<uint32_t>(selected.green()) << 8) | static_cast<uint32_t>(selected.blue());
    updateColorButton(index);
}

void OsdDialog::updateColorButton(uint32_t index)
{
    auto &c = controls_[index];
    c.color->setText(QStringLiteral("#%1").arg(c.colorRgb, 6, 16, QLatin1Char('0')).toUpper());
    const uint32_t brightness = 299u * ((c.colorRgb >> 16) & 0xffu) +
                                587u * ((c.colorRgb >> 8) & 0xffu) +
                                114u * (c.colorRgb & 0xffu);
    c.color->setStyleSheet(QStringLiteral("background-color: #%1; color: %2;")
        .arg(c.colorRgb, 6, 16, QLatin1Char('0'))
        .arg(brightness >= 128000u ? QStringLiteral("#080e15") : QStringLiteral("#ffffff")));
}

void OsdDialog::apply(uint32_t index)
{
    if (!updatePlacement(index)) return;
    auto &c = controls_[index];
    QString error;
    if (!source_->setOsd(index, c.text->text(), c.font->currentText(), c.x->value(), c.y->value(),
                         static_cast<uint32_t>(c.fontSize->value()), c.colorRgb, &error))
        c.status->setText(error);
    else
        c.status->setText(tr("OSD is saved and shown; it will also be applied on the next Start."));
}

QSize OsdDialog::exportSize(QPoint *origin) const
{
    const int mode = exportSizeMode_->currentData().toInt();
    if (mode == FitText)
        return minimumExportSize(origin);
    if (mode == Custom)
        return QSize(exportWidth_->value(), exportHeight_->value());
    const auto signal = source_ ? source_->signalStatus() : gvfg_signal_status_t{};
    return signal.connected ? QSize(signal.width, signal.height) : QSize();
}

QSize OsdDialog::minimumExportSize(QPoint *origin) const
{
    const unsigned mask = exportSlots_->currentData().toUInt();
    unsigned active = 0;
    for (size_t i = 0; i < controls_.size(); ++i)
        if ((mask & (1u << i)) && !controls_[i].text->text().isEmpty())
            active |= 1u << i;

    const bool preservePositions = active == 3;
    if (origin && active)
    {
        const auto &first = controls_[(active & 1u) ? 0 : 1];
        *origin = QPoint(first.x->value(), first.y->value());
        if (preservePositions)
            *origin = QPoint(qMin(origin->x(), controls_[1].x->value()),
                             qMin(origin->y(), controls_[1].y->value()));
    }
    QSize minimum(1, 1);
    for (size_t i = 0; i < controls_.size(); ++i)
    {
        if (!(active & (1u << i))) continue;
        const auto &c = controls_[i];
        const QByteArray text = c.text->text().toLatin1();
        const QByteArray font = c.font->currentText().toUtf8();
        gvfg_channel_osd_config_t config{};
        config.text = text.constData();
        config.font_family = font.constData();
        config.font_size_px = static_cast<uint32_t>(c.fontSize->value());
        uint32_t width = 0, height = 0;
        if (gvfg_measure_osd_text(&config, &width, &height) != GVFG_OK)
            return {};

        const qint64 right = static_cast<qint64>(width) + (preservePositions ? c.x->value() : 0)
                            - (origin && preservePositions ? origin->x() : 0);
        const qint64 bottom = static_cast<qint64>(height) + (preservePositions ? c.y->value() : 0)
                             - (origin && preservePositions ? origin->y() : 0);
        // Keep out-of-range bounds distinguishable without overflowing QSize.
        minimum.setWidth(qMax(minimum.width(), static_cast<int>(qMin<qint64>(right, maximumCustomExportDimension + 1))));
        minimum.setHeight(qMax(minimum.height(), static_cast<int>(qMin<qint64>(bottom, maximumCustomExportDimension + 1))));
    }
    return minimum;
}

void OsdDialog::updateCustomExportLimits()
{
    if (!exportSlots_ || exportSizeMode_->currentData().toInt() != Custom) return;
    const QSize minimum = minimumExportSize();
    exportWidth_->setMinimum(qBound(1, minimum.width(), maximumCustomExportDimension));
    exportHeight_->setMinimum(qBound(1, minimum.height(), maximumCustomExportDimension));
}

void OsdDialog::exportBmp()
{
    if (exportSizeMode_->currentData().toInt() == MatchVideo && exportSize().isEmpty())
    {
        exportStatus_->setText(tr("Video size is unknown. Select Custom to enter a size without starting capture."));
        return;
    }
    // Pick a path before rendering: a nested dialog event loop must not borrow
    // an SDK snapshot that another render on the GUI thread could invalidate.
    QString path = QFileDialog::getSaveFileName(this, tr("Export OSD checkerboard preview"),
        exportSizeMode_->currentData().toInt() == FitText ? QStringLiteral("osd.bmp")
                                                         : QStringLiteral("osd_full_frame.bmp"),
        tr("Bitmap (*.bmp)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QStringLiteral(".bmp"), Qt::CaseInsensitive)) path += QStringLiteral(".bmp");

    // Read the resolution again after the save dialog's event loop.
    const int mode = exportSizeMode_->currentData().toInt();
    QPoint origin;
    const QSize size = exportSize(&origin);
    if (size.isEmpty())
    {
        exportStatus_->setText(mode == FitText ? tr("Unable to measure OSD text.")
            : tr("Video size is unknown. Select Custom to enter a size without starting capture."));
        return;
    }
    if (mode == FitText &&
        (size.width() > maximumCustomExportDimension || size.height() > maximumCustomExportDimension))
    {
        exportStatus_->setText(tr("The selected OSDs exceed the 8192 px export limit. Reduce the text size or move the OSDs closer together."));
        return;
    }
    if (mode == Custom)
    {
        const QSize minimum = minimumExportSize();
        if (minimum.isEmpty())
        {
            exportStatus_->setText(tr("Unable to measure OSD text."));
            return;
        }
        if (size.width() < minimum.width() || size.height() < minimum.height())
        {
            exportStatus_->setText(tr("The selected OSDs do not fit within the custom export size. Reduce the text size or adjust the OSD positions."));
            return;
        }
    }
    std::array<QByteArray, GVFG_OSD_SLOT_COUNT> texts, fonts;
    std::array<gvfg_channel_osd_config_t, GVFG_OSD_SLOT_COUNT> configs{};
    const unsigned exportMask = exportSlots_->currentData().toUInt();
    for (size_t i = 0; i < configs.size(); ++i)
    {
        if (!(exportMask & (1u << i)))
            continue;
        const auto &c = controls_[i];
        texts[i] = c.text->text().toLatin1();
        fonts[i] = c.font->currentText().toUtf8();
        auto &config = configs[i];
        config.text = texts[i].constData();
        config.font_family = fonts[i].constData();
        config.font_size_px = static_cast<uint32_t>(c.fontSize->value());
        config.color_rgb = c.colorRgb;
        config.x = c.x->value() - origin.x();
        config.y = c.y->value() - origin.y();
    }
    gvfg_osd_bitmap_t bitmap{};
    const auto result = gvfg_render_osd_frame_bgra(
        static_cast<uint32_t>(size.width()), static_cast<uint32_t>(size.height()),
        texts[0].isEmpty() ? nullptr : &configs[0],
        texts[1].isEmpty() ? nullptr : &configs[1], &bitmap);
    if (result != GVFG_OK)
    {
        exportStatus_->setText(tr("Unable to render bitmap: %1").arg(QString::fromUtf8(gvfg_strerror(result))));
        return;
    }

    // On Windows, ARGB32_Premultiplied is stored as B,G,R,A bytes.
    // This is a read-only view: keep the SDK's original pixels intact.
    const QImage glyph(bitmap.data, static_cast<int>(bitmap.width), static_cast<int>(bitmap.height),
                       static_cast<qsizetype>(bitmap.stride), QImage::Format_ARGB32_Premultiplied);
    QImage preview(glyph.size(), QImage::Format_RGB32);
    if (glyph.isNull() || preview.isNull())
    {
        exportStatus_->setText(tr("Unable to allocate BMP preview."));
        return;
    }
    {
        QPainter painter(&preview);
        constexpr int tileSize = 16;
        for (int y = 0; y < preview.height(); y += tileSize)
            for (int x = 0; x < preview.width(); x += tileSize)
                painter.fillRect(x, y, tileSize, tileSize,
                    ((x / tileSize + y / tileSize) & 1) ? QColor(176, 176, 176) : QColor(224, 224, 224));
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.drawImage(0, 0, glyph);
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
    {
        exportStatus_->setText(tr("Unable to save BMP: %1").arg(file.errorString()));
        return;
    }
    if (!preview.save(&file, "BMP"))
    {
        exportStatus_->setText(tr("Unable to write BMP: %1").arg(file.errorString()));
        return;
    }
    if (!file.commit())
    {
        exportStatus_->setText(tr("Unable to save BMP: %1").arg(file.errorString()));
        return;
    }
    exportStatus_->setText(tr("Saved %1 x %2 px OSD preview.\n%3")
        .arg(bitmap.width).arg(bitmap.height).arg(path));
}

void OsdDialog::clear(uint32_t index)
{
    QString error;
    if (!source_ || !source_->clearOsd(index, &error))
        controls_[index].status->setText(error.isEmpty() ? tr("GVFG source is unavailable.") : error);
    else
        controls_[index].status->setText(tr("OSD settings and cached glyphs were cleared. Apply before showing again."));
}

void OsdDialog::setVisible(uint32_t index, bool visible)
{
    QString error;
    if (!source_ || !source_->setOsdVisible(index, visible, &error))
        controls_[index].status->setText(error.isEmpty() ? tr("GVFG source is unavailable.") : error);
    else
        controls_[index].status->setText(visible ? tr("OSD is shown using its saved settings.")
                                               : tr("OSD is hidden. Settings and cached glyphs are retained."));
}

bool OsdDialog::updatePlacement(uint32_t index, bool initializeBottomRight)
{
    auto &c = controls_[index];
    if (!source_)
    {
        c.bounds->setText(tr("GVFG source is unavailable."));
        c.apply->setEnabled(false);
        return false;
    }

    GvfgSource::OsdPlacement placement;
    QString error;
    if (!source_->osdPlacement(c.text->text(), c.font->currentText(), static_cast<uint32_t>(c.fontSize->value()),
                               &placement, &error))
    {
        c.bounds->setText(error.isEmpty() ? tr("Unable to measure OSD text.") : error);
        c.apply->setEnabled(false);
        return false;
    }

    if (initializeBottomRight)
    {
        c.x->setValue(qMax(0, defaultFrameWidth - placement.textSize.width()));
        c.y->setValue(qMax(0, defaultFrameHeight - placement.textSize.height()));
    }

    const QString textSize = tr("Text: %1 x %2 px.")
                                 .arg(placement.textSize.width())
                                 .arg(placement.textSize.height());
    if (!placement.frameKnown())
    {
        c.x->setEnabled(true);
        c.y->setEnabled(true);
        c.x->setRange(0, (std::numeric_limits<int>::max)());
        c.y->setRange(0, (std::numeric_limits<int>::max)());
        c.bounds->setText(
            textSize + QLatin1Char('\n') +
            tr("Frame size is not yet known. Apply saves X/Y; they will be adjusted when Start determines the frame size."));
        c.apply->setEnabled(true);
        return true;
    }

    if (!placement.fits())
    {
        // There is no valid placement. Preserve the draft coordinates instead
        // of clamping them to zero while the source keeps its pending values.
        c.x->setEnabled(false);
        c.y->setEnabled(false);
        c.bounds->setText(
            tr("Frame: %1 x %2 px. %3\nText does not fit the frame. Reduce the font size or shorten the text. X/Y are retained until the text fits.")
                .arg(placement.frameSize.width())
                .arg(placement.frameSize.height())
                .arg(textSize));
        c.apply->setEnabled(false);
        return false;
    }

    c.x->setEnabled(true);
    c.y->setEnabled(true);
    const int maximumX = placement.frameSize.width() - placement.textSize.width();
    const int maximumY = placement.frameSize.height() - placement.textSize.height();
    c.x->setRange(0, maximumX);
    c.y->setRange(0, maximumY);
    const QString bounds = tr("Frame: %1 x %2 px. %3\nX: 0..%4; Y: 0..%5.")
                         .arg(placement.frameSize.width())
                         .arg(placement.frameSize.height())
                         .arg(textSize)
                         .arg(maximumX)
                         .arg(maximumY);
    c.bounds->setText(bounds);
    c.apply->setEnabled(true);
    return true;
}
