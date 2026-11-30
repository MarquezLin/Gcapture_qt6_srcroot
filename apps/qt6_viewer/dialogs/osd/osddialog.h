#pragma once

#include <QDialog>
#include <array>
#include <cstdint>
#include <gvfg_osd.h>

class GvfgSource;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QComboBox;

class OsdDialog final : public QDialog
{
    Q_OBJECT
public:
    explicit OsdDialog(GvfgSource *source, QWidget *parent = nullptr);
private:
    struct Controls
    {
        QLineEdit *text = nullptr;
        QComboBox *font = nullptr;
        QSpinBox *x = nullptr, *y = nullptr, *fontSize = nullptr;
        QPushButton *color = nullptr, *apply = nullptr;
        QLabel *bounds = nullptr, *status = nullptr;
        uint32_t colorRgb = 0xffffffu;
    };
    void refreshFonts(bool initializePositions = false);
    void chooseColor(uint32_t index);
    void apply(uint32_t index);
    void exportBmp();
    QSize exportSize(QPoint *origin = nullptr) const;
    QSize minimumExportSize(QPoint *origin = nullptr) const;
    void updateCustomExportLimits();
    void clear(uint32_t index);
    void setVisible(uint32_t index, bool visible);
    void updateColorButton(uint32_t index);
    bool updatePlacement(uint32_t index, bool initializeBottomRight = false);
    GvfgSource *source_ = nullptr;
    QLabel *exportStatus_ = nullptr;
    QComboBox *exportSlots_ = nullptr;
    QComboBox *exportSizeMode_ = nullptr;
    QSpinBox *exportWidth_ = nullptr;
    QSpinBox *exportHeight_ = nullptr;
    std::array<Controls, GVFG_OSD_SLOT_COUNT> controls_;
};
