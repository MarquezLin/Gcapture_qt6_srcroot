#pragma once

#include "ai/ai_frame_analyzer.h"

#include <QPointer>
#include <QSize>
#include <QVector>
#include <QWidget>

// Draws detection boxes over a widget whose pixels belong to a native D3D
// swap chain. Qt cannot paint over that child HWND, so the overlay is a
// separate translucent window owned by the target's top-level window. It
// ignores input, never takes focus, and follows the target's on-screen
// geometry and visibility.
class DetectionOverlay final : public QWidget
{
    Q_OBJECT

public:
    explicit DetectionOverlay(QWidget *target);
    ~DetectionOverlay() override;

    // `frameSize` is the source frame the boxes are measured in. The native
    // previews draw that frame aspect-fit and centered in the target.
    void setDetections(const QVector<AiDetection> &detections, const QSize &frameSize);
    void clearDetections();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void watchAncestors();
    void unwatchAncestors();
    void syncToTarget();

    QPointer<QWidget> target_;
    QVector<QPointer<QWidget>> watched_;
    QVector<AiDetection> detections_;
    QSize frameSize_;
};
