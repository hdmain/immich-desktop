#pragma once

#include <QHash>
#include <QImage>
#include <QPointF>
#include <QWidget>

#include <functional>

class QFrame;
class QLabel;
class QPushButton;

namespace Aurora {

class ImmichClient;
class MapCanvas;
class ThemeManager;

// A map drawn with MapLibre from the Immich server's map style (Immich's own
// tiles unless an admin changed them), in the theme's colours, with one marker.
// Only built with IMMICH_ENABLE_MAP.
class MapView final : public QWidget {
    Q_OBJECT

public:
    enum class Mode {
        Preview, // A click asks to open something bigger (after ruling out a double-click).
        Picker,  // A click places the marker.
    };

    MapView(ImmichClient *client, ThemeManager *themeManager, Mode mode, QWidget *parent = nullptr);
    ~MapView() override;

    // Draw icons for the map at this ratio: MapLibre's Qt layer ignores a QImage's
    // device pixel ratio and takes every icon as 1x, so drawing at the screen's
    // ratio makes them too big on scaled screens (and inconsistently so).
    static constexpr qreal kIconPixelRatio = 1.0;
    // Whether this system can draw maps (they need OpenGL). Without it a MapView
    // shows a note instead: Qt 6.4 crashes drawing a window with a GL widget then.
    static bool isSupported();

    void setLocation(double latitude, double longitude, double zoom = 11.0);
    void setMarker(double latitude, double longitude);
    void showWorld();

    // Each call replaces the previous set; the marker stays separate.
    struct Symbol {
        double latitude = 0.0;
        double longitude = 0.0;
        QString icon;
    };
    void setIcon(const QString &name, const QImage &image);
    void setSymbols(const QList<Symbol> &symbols);
    void fitBounds(double south, double west, double north, double east, double maximumZoom = 16.0);
    void zoomAround(double latitude, double longitude, double steps);
    double zoom() const;
    QPointF pixelFor(double latitude, double longitude) const;
    QPointF coordinateAt(const QPointF &pixel) const; // x = latitude, y = longitude
    bool isReady() const { return m_ready; }
    QPushButton *addCornerButton(const QString &iconResource, const QString &toolTip);
    // Gets first say on a double-click; returning true skips the usual zoom in.
    void setDoubleClickHandler(std::function<bool(double latitude, double longitude)> handler);

signals:
    void clicked(double latitude, double longitude);
    // The map stopped moving or zooming (or first became ready).
    void viewChanged();

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    friend class MapCanvas;
    void mapReady();
    void applyStyle();
    void applyMarker();
    void addMarkerIcon();
    void applySymbols();
    void zoomBy(double steps);
    void styleButtons();

    ImmichClient *m_client;
    ThemeManager *m_themeManager;
    MapCanvas *m_canvas = nullptr; // Null without OpenGL.
    QLabel *m_attribution;
    QFrame *m_zoomButtons; // + and −, for people who don't zoom with the wheel.
    QPushButton *m_cornerButton = nullptr;
    QString m_cornerIcon;
    std::function<bool(double, double)> m_doubleClickHandler;
    QString m_appliedStyle;
    bool m_ready = false;
    double m_latitude = 20.0;
    double m_longitude = 0.0;
    double m_zoom = 1.0;
    bool m_hasMarker = false;
    double m_markerLatitude = 0.0;
    double m_markerLongitude = 0.0;
    quint32 m_markerId = 0;
    bool m_markerAdded = false;
    QHash<QString, QImage> m_icons;
    QList<Symbol> m_symbols;
    QList<quint32> m_symbolIds;
};

} // namespace Aurora
