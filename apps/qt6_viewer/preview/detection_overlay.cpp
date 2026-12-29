#include "detection_overlay.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QPen>

DetectionOverlay::DetectionOverlay(QWidget *target)
    : QWidget(target ? target->window() : nullptr,
              Qt::Tool | Qt::FramelessWindowHint | Qt::WindowTransparentForInput |
                  Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint),
      target_(target)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    watchAncestors();
}

DetectionOverlay::~DetectionOverlay()
{
    unwatchAncestors();
}

void DetectionOverlay::setDetections(const QVector<AiDetection> &detections, const QSize &frameSize)
{
    detections_ = detections;
    frameSize_ = frameSize;
    syncToTarget();
    update();
}

void DetectionOverlay::clearDetections()
{
    detections_.clear();
    frameSize_ = QSize();
    syncToTarget();
}

void DetectionOverlay::watchAncestors()
{
    // A move or resize of any ancestor can move the target on screen without
    // the target itself receiving an event, so watch the whole chain.
    for (QWidget *w = target_; w; w = w->parentWidget())
    {
        w->installEventFilter(this);
        watched_.push_back(w);
        if (w->isWindow())
            break;
    }
}

void DetectionOverlay::unwatchAncestors()
{
    for (const QPointer<QWidget> &w : watched_)
    {
        if (w)
            w->removeEventFilter(this);
    }
    watched_.clear();
}

bool DetectionOverlay::eventFilter(QObject *watched, QEvent *event)
{
    switch (event->type())
    {
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::WindowStateChange:
        syncToTarget();
        break;
    case QEvent::ParentChange:
        unwatchAncestors();
        if (target_ && target_->window() != parentWidget())
        {
            setParent(target_->window(), windowFlags());
        }
        watchAncestors();
        syncToTarget();
        break;
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void DetectionOverlay::syncToTarget()
{
    const bool targetShown = target_ && target_->isVisible() && !target_->window()->isMinimized();
    if (!targetShown || detections_.isEmpty() || !frameSize_.isValid())
    {
        if (isVisible())
            hide();
        return;
    }

    const QRect globalRect(target_->mapToGlobal(QPoint(0, 0)), target_->size());
    if (geometry() != globalRect)
        setGeometry(globalRect);
    if (!isVisible())
        show();
}

void DetectionOverlay::paintEvent(QPaintEvent *)
{
    if (detections_.isEmpty() || !frameSize_.isValid())
        return;

    // Same aspect-fit, centered placement the native previews use.
    const QSizeF frame(frameSize_);
    const QSizeF fit = frame.scaled(QSizeF(size()), Qt::KeepAspectRatio);
    const QPointF origin((width() - fit.width()) * 0.5, (height() - fit.height()) * 0.5);
    const qreal scale = fit.width() / frame.width();

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QFont font = painter.font();
    font.setPixelSize(14);
    font.setBold(true);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    const QColor boxColor(0, 230, 118);

    for (const AiDetection &det : detections_)
    {
        const QRectF box(origin + det.box.topLeft() * scale, det.box.size() * scale);
        painter.setPen(QPen(boxColor, 2.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(box);

        const QString label = QStringLiteral("face %1").arg(det.score, 0, 'f', 2);
        const QSizeF labelSize(metrics.horizontalAdvance(label) + 8.0, metrics.height() + 2.0);
        QPointF labelPos(box.left() - 1.0, box.top() - labelSize.height());
        if (labelPos.y() < 0.0)
            labelPos.setY(box.top());
        const QRectF labelRect(labelPos, labelSize);
        painter.fillRect(labelRect, boxColor);
        painter.setPen(Qt::black);
        painter.drawText(labelRect, Qt::AlignCenter, label);
    }
}
