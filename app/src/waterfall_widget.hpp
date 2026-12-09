// The waterfall: newest row at the top, frequency across in kHz from the center, stream time down the left, the color
// scale on the right in dBFS, and a marker per track, which a click picks (trackClicked); a click near no marker gives its frequency
// (frequencyClicked). The arithmetic is in core/waterfall.hpp.
#pragma once

#include "waterfall.hpp"

#include <QImage>
#include <QLine>
#include <QPixmap>
#include <QRect>
#include <QRegion>
#include <QString>
#include <QWidget>

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace kz4ap::app {

class WaterfallWidget : public QWidget {
    Q_OBJECT

public:
    struct Marker {
        std::uint32_t id = 0;
        double freq_hz = 0;
        bool live = true;
        bool selected = false;
    };

    explicit WaterfallWidget(QWidget* parent = nullptr);

    // A new stream: forgets all rows.
    // center_hz: the radio's tuned frequency, when known, named in the title; time_origin_s: the stream time of the rows' zero, s
    // (a stream begun part way into a recording).
    void start(double sample_rate_hz, int fft_bins, std::optional<double> center_hz = std::nullopt, double time_origin_s = 0.0);
    void add_rows(std::vector<WaterfallRow>&& rows);
    // The axis labeled with frequencies themselves, kHz, origin_hz + the frequency from the center (the plain decoder's audio), under
    // this title; none: kHz from the center, as by default.
    void set_absolute_axis(std::optional<double> origin_hz, const QString& title);
    void set_markers(std::vector<Marker> markers);
    // Calls written on the picture, each just right of its frequency at the top, most important first: lanes of labels without
    // overlap (place_labels); what fits in none is left out. Empty in decoder-only mode.
    struct CallLabel {
        double freq_hz = 0;  // Hz from the center
        QString text;
        bool recent = true;  // heard lately: drawn brighter
    };
    void set_call_labels(std::vector<CallLabel> labels);
    // Lanes of call labels, and the gap kept between two labels in a lane, pixels (heuristics).
    static constexpr int kLabelLanes = 3;
    static constexpr int kLabelGapPx = 6;

    // The color scale. In automatic mode the floor follows the noise (NoiseFloorTracker) and floorChanged says so.
    void set_floor_dbfs(double floor_dbfs);
    void set_range_db(double range_db);
    void set_auto_floor(bool on);
    // Receiver audio: the automatic floor follows the receiver's filter's noise (NoiseFloorTracker::set_receiver_audio).
    void set_receiver_audio_floor(bool on) { floor_tracker_.set_receiver_audio(on); }
    const DbScale& scale() const { return scale_; }

    // A click in the band of marker triangles picks the marker nearest to it across within this, pixels (heuristic: the marker's
    // triangle is 8 pixels wide). A click in the picture picks one only within the click's reach, click_reach_hz (30 Hz, or a pixel
    // if wider), and otherwise gives its frequency (frequencyClicked).
    static constexpr int kPickPx = 8;
    // A frequency marked with a dashed line down the picture (the one-signal pane waiting there for a signal), Hz from the center as
    // the markers' are; none: no line.
    void set_waiting_hz(std::optional<double> freq_hz);
    // What a click at this frequency (Hz from the center) on the picture does: trackClicked or frequencyClicked, as for the mouse. For
    // runs without an operator (the transport's click=KHZ).
    void click_at_hz(double freq_hz);
    // The width of a pixel of the picture now, Hz (the span over the plot's width); 0 before a stream starts.
    double pixel_hz() const { return started_ ? axis_.sample_rate_hz / plot_rect().width() : 0.0; }

signals:
    void floorChanged(double floor_dbfs);
    // A click at a marker (kPickPx in the band, the click's reach in the picture): that track.
    void trackClicked(std::uint32_t id);
    // A click in the picture with no marker within its reach: the frequency clicked, Hz from the center (the widget's, as the
    // markers' are), and the reach, Hz (click_reach_hz: 30 Hz, or one pixel at the present zoom if wider).
    void frequencyClicked(double freq_hz, double reach_hz);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    QRect plot_rect() const;
    void rebuild_image();
    void draw_row_into_image(const WaterfallRow& row);
    // What does not change with each row, drawn once and blitted: the background, the title, the axes, the color scale.
    void draw_chrome();
    // The markers' band above the plot, and their lines into it, which change only when a marker moves by a pixel.
    void draw_marker_band();
    QRect marker_band_rect() const;
    // What a new row moves: the picture and the time ruler beside it.
    QRegion scrolling_region() const;
    // A click at x, pixels in the plot, in the band of triangles or the picture: a marker as kPickPx says, else the frequency there.
    void click_at_x(int x, bool in_band);

    // Rows kept to redraw after a resize or a change of scale, newest last; a 4K display's height (heuristic).
    static constexpr std::size_t kHistoryRows = 2160;

    FrequencyAxis axis_;
    bool started_ = false;
    std::optional<double> center_hz_;
    std::optional<double> absolute_origin_hz_;
    QString absolute_title_;
    double time_origin_s_ = 0.0;
    DbScale scale_;
    bool auto_floor_ = true;
    NoiseFloorTracker floor_tracker_;
    std::deque<WaterfallRow> history_;
    std::vector<Marker> markers_;
    std::vector<int> marker_x_;   // pixels in the plot, one per marker, -1 outside it: what the band was drawn from
    QPixmap chrome_;
    QPixmap marker_band_;
    bool chrome_stale_ = true;
    bool markers_stale_ = true;
    std::array<std::vector<QLine>, 2> marker_lines_;  // into the plot: live, ended
    std::optional<QLine> selected_line_;
    std::optional<double> waiting_hz_;
    std::vector<CallLabel> call_labels_;
    struct PlacedLabel {
        QRect rect;  // in the widget
        QString text;
        bool recent = true;
    };
    std::vector<PlacedLabel> placed_labels_;  // laid out for the plot's present width; redone with the labels or a resize
    void place_call_labels();
    QImage image_;       // the plot, used as a ring: head_ is the scan line of the newest row
    int head_ = 0;
    std::vector<float> scratch_;
};

}  // namespace kz4ap::app
