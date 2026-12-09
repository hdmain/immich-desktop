#pragma once

#include "core/ImmichTypes.h"

#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QStringList>
#include <QTimer>

namespace Aurora {

class ImmichClient;
class MapView;
class ThemeManager;

// Geotagged photos on a MapView; nearby ones share a marker that splits as you
// zoom in. Used by the Map page and the info panel's map.
class PhotoMarkers final : public QObject {
    Q_OBJECT

public:
    struct Group {
        QStringList assetIds; // The first is the one on the marker.
        QString title;        // The city most of them are in, if known.
        QString bbox;         // west,south,east,north around them, for the timeline.
    };

    PhotoMarkers(MapView *map, ImmichClient *client, ThemeManager *themeManager,
                 QObject *parent = nullptr);

    void setMarkers(const QList<ImmichMapMarker> &markers);
    bool isEmpty() const { return m_markers.isEmpty(); }
    void fitAll(double maximumZoom = 12.0);
    // Doesn't draw the spot this photo is in (e.g. the info panel's pin marks it);
    // it can still be clicked to open the other photos taken there.
    void setHiddenAsset(const QString &assetId);
    // How far apart (in pixels) photos must be to get their own marker.
    void setSpacing(double spacing);
    // How many of the biggest groups in view show a photo (the rest show a count).
    void setPhotoLimit(int limit);

signals:
    void groupClicked(const Aurora::PhotoMarkers::Group &group);

private:
    struct Marker {
        ImmichMapMarker marker;
        double x = 0.0; // Web Mercator, 0..1, so grouping needs no map calls.
        double y = 0.0;
    };
    struct Placed {
        double latitude = 0.0;
        double longitude = 0.0;
        QList<int> members;
    };

    void regroup();
    void scheduleRegroup(); // Debounce pan/zoom; data changes still call regroup() now.
    const Placed *placedAt(double latitude, double longitude) const;
    bool zoomTo(double latitude, double longitude);
    Group describe(const Placed &placed) const;
    QString circleIcon(int count);
    QString photoIcon(const QString &assetId, int count);

    MapView *m_map;
    ImmichClient *m_client;
    ThemeManager *m_themeManager;
    QList<Marker> m_markers;
    QList<Placed> m_placed;
    QString m_hiddenAsset;
    double m_spacing = 64.0;
    int m_photoLimit = 6; // Groups in view that get a thumbnail, biggest first.
    QSet<QString> m_icons;
    QHash<QString, QPixmap> m_thumbnails;
    QSet<QString> m_requestedThumbnails;
    QTimer m_thumbnailTimer; // Redraws once a batch of thumbnails has arrived.
    QTimer m_regroupTimer;   // Coalesces MapView::viewChanged during pan/zoom.
};

} // namespace Aurora
