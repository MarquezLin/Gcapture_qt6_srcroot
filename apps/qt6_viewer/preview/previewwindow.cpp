#include "previewwindow.h"
#include "ui_previewwindow.h"
#include "detection_overlay.h"

#include <QGuiApplication>
#include <QScreen>
#include <QSize>
#include <QRect>
#include <QGridLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPixmap>
#include <QResizeEvent>

previewwindow::previewwindow(QWidget *parent)
    : QWidget(parent), ui(new Ui::previewwindow)
{
    ui->setupUi(this);

    setAttribute(Qt::WA_DeleteOnClose, false);
    installEventFilter(this);
    if (ui->previewHost)
        ui->previewHost->installEventFilter(this);
}

previewwindow::~previewwindow()
{
    // The overlay is a window owned by the top-level window, not our child.
    delete detectionOverlay_;
    delete ui;
}

void *previewwindow::previewHwnd() const
{
    return reinterpret_cast<void *>(ui->previewHost->winId());
}

bool previewwindow::eventFilter(QObject *watched, QEvent *event)
{
    if ((watched == this || (ui && watched == ui->previewHost) || watched == importedImageLabel_) &&
        event->type() == QEvent::MouseButtonDblClick)
    {
        const auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() == Qt::LeftButton)
        {
            emit doubleClicked();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void previewwindow::clearFrame()
{
    if (importedImageLabel_)
    {
        importedImageLabel_->clear();
        importedImageLabel_->hide();
    }
    importedImage_ = QImage();
    clearDetections();
}

QSize previewwindow::resizeToSourceContent(int sourceWidth, int sourceHeight)
{
    if (sourceWidth <= 0 || sourceHeight <= 0 || !ui || !ui->previewHost)
        return size();

    QSize targetContent(sourceWidth, sourceHeight);

    // Avoid creating a window larger than the usable desktop area.
    // 4K or larger sources are scaled down for the initial open only; users can
    // still resize the preview window manually afterwards.
    QScreen *s = screen();
    if (!s)
        s = QGuiApplication::primaryScreen();
    if (s)
    {
        const QRect avail = s->availableGeometry();
        const QSize maxContent(qMax(320, int(avail.width() * 0.85)),
                               qMax(240, int(avail.height() * 0.85)));
        if (targetContent.width() > maxContent.width() || targetContent.height() > maxContent.height())
            targetContent.scale(maxContent, Qt::KeepAspectRatio);
    }

    const QSize currentHost = ui->previewHost->size().isValid() ? ui->previewHost->size() : QSize(1, 1);
    QSize targetWindow = size() + (targetContent - currentHost);
    targetWindow.setWidth(qMax(320, targetWindow.width()));
    targetWindow.setHeight(qMax(240, targetWindow.height()));

    resize(targetWindow);
    return targetContent;
}

void previewwindow::setFrame(const QImage &img)
{
    setImportedFrame(img);
}

void previewwindow::setImportedFrame(const QImage &img)
{
    if (img.isNull() || !ui || !ui->previewHost)
        return;

    if (!importedImageLabel_)
    {
        importedImageLabel_ = new QLabel(ui->previewHost);
        importedImageLabel_->setAlignment(Qt::AlignCenter);
        importedImageLabel_->setAutoFillBackground(true);
        importedImageLabel_->installEventFilter(this);

        auto *hostLayout = new QGridLayout(ui->previewHost);
        hostLayout->setContentsMargins(0, 0, 0, 0);
        hostLayout->setSpacing(0);
        hostLayout->addWidget(importedImageLabel_, 0, 0);
    }

    importedImage_ = img;
    updateImportedPixmap();
    importedImageLabel_->show();
    importedImageLabel_->raise();
}

void previewwindow::updateImportedPixmap()
{
    if (!importedImageLabel_ || importedImage_.isNull() || !ui || !ui->previewHost)
        return;

    const QSize targetSize = ui->previewHost->size();
    if (targetSize.width() <= 0 || targetSize.height() <= 0)
        return;

    const QImage scaled = importedImage_.scaled(targetSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    importedImageLabel_->setPixmap(QPixmap::fromImage(scaled));
}

void previewwindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateImportedPixmap();
}

void previewwindow::closeEvent(QCloseEvent *event)
{
    event->ignore();
    hide();
}

void previewwindow::setDetections(const QVector<AiDetection> &detections, const QSize &frameSize)
{
    if (!ui || !ui->previewHost)
        return;
    if (!detectionOverlay_)
        detectionOverlay_ = new DetectionOverlay(ui->previewHost);
    detectionOverlay_->setDetections(detections, frameSize);
}

void previewwindow::clearDetections()
{
    if (detectionOverlay_)
        detectionOverlay_->clearDetections();
}
