#ifndef RAWPREVIEWWIDGET_H
#define RAWPREVIEWWIDGET_H

#include "rawframe.h"
#include "dicomframe.h"

#include <QWidget>

class RawPreviewWidget : public QWidget
{
    Q_OBJECT

public:
    explicit RawPreviewWidget(QWidget *parent = nullptr);
    ~RawPreviewWidget() override;

    void setFrame(const RawFrame *frame);
    void setTiffImage(const QImage &image);

    void setDicomFrame(
        const DicomFrame *frame,
        const QImage &displayImage);

    void updateDicomDisplay(
        const QImage &displayImage);

    void setHexadecimal(bool enabled);
    void resetView();
    void actualSize();

signals:
    void pixelTextChanged(const QString &text);
    void zoomChanged(double zoom);

protected:
    void showEvent(QShowEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

private:
    QPoint imagePixelAt(
        const QPointF &widgetPos) const;

    QPointF imageTopLeft() const;
    QString tiffSampleText(int x, int y, bool multiline) const;

    void updateD3dPreview();
    void updateD3dSurfaceGeometry();

    const RawFrame *frame_ = nullptr;

    const DicomFrame *dicomFrame_ = nullptr;

    QImage preview_;

    QWidget *d3dSurface_ = nullptr;
    void *previewHandle_ = nullptr;
    bool d3dReady_ = false;
    bool d3dFramePresented_ = false;

    double zoom_ = 1.0;
    bool fitToWindow_ = true;
    QPointF pan_;

    bool panning_ = false;
    QPoint lastMouse_;

    bool hexadecimal_ = false;
};

#endif
