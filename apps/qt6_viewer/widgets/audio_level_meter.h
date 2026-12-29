#pragma once

#include <QElapsedTimer>
#include <QWidget>

// Horizontal stereo peak meter in the style of an OBS mixer channel:
// one bar per channel (L on top, R below), green/yellow/red zones on a
// -60..0 dBFS scale, a held peak tick, and a dB scale underneath.
class AudioLevelMeter : public QWidget
{
    Q_OBJECT

public:
    explicit AudioLevelMeter(QWidget *parent = nullptr);

    // Linear peak amplitudes (1.0 = 0 dBFS) measured since the previous call.
    void setPeaks(float left, float right);
    // Drop to silence immediately, e.g. when monitoring stops.
    void reset();

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    struct Channel
    {
        float levelDb;    // Displayed level, falls back at a fixed rate.
        float holdDb;     // Held peak tick.
        qint64 holdSetMs; // When holdDb was last raised.
    };

    void advance(Channel &channel, float peakDb, float elapsedSec, qint64 nowMs);

    Channel channels_[2];
    QElapsedTimer clock_;
    qint64 lastUpdateMs_ = 0;
};
