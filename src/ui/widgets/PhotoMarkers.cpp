#include "ui/widgets/PhotoMarkers.h"

#include "core/ImmichClient.h"
#include "core/ThemeManager.h"
#include "ui/widgets/MapView.h"

#include <QApplication>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace Aurora {

namespace {

constexpr double kTileSize = 512.0; // MapLibre's world is 512 px wide at zoom 0.
constexpr int kPhotoSize = 48;     // A marker's thumbnail.
constexpr double kReach = 28.0;    // How close a click must be to a marker.

QString countLabel(int count)
{
    if (count < 1000)
        return QString::number(count);
    if (count < 10000)
        return QStringLiteral("%1k").arg(count / 1000.0, 0, 'f', 1);
    return QStringLiteral("%1k").arg(count / 1000);
}

QImage circleImage(const QColor &accent, int diameter, const QString &text, const QFont &font,
                   qreal ratio)
{
    const int size = diameter + 4;
    QImage image(QSize(size, size) * ratio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(Qt::white, 2));
    QColor fill = accent;
    fill.setAlphaF(text.isEmpty() ? 1.0 : 0.88);
    painter.setBrush(fill);
    painter.drawEllipse(QRectF(2, 2, diameter, diameter));
    if (!text.isEmpty()) {
        QFont bold = font;
        bold.setBold(true);
        bold.setPixelSize(diameter < 34 ? 12 : 13);
        painter.setFont(bold);
        painter.setPen(Qt::white);
        painter.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, text);
    }
    return image;
}

// Like Google Photos' map: the photo in a rounded frame, the count in a badge.
QImage thumbnailImage(const QPixmap &thumbnail, const QColor &accent, const QString &count,
                      const QFont &font, qreal ratio)
{
    constexpr int photo = kPhotoSize;
    constexpr int margin = 8; // Room for the badge to stick out.
    const int size = photo + 2 * margin;
    QImage image(QSize(size, size) * ratio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF frame(margin, margin, photo, photo);
    QPainterPath clip;
    clip.addRoundedRect(frame, 8, 8);
    painter.save();
    painter.setClipPath(clip);
    const QSizeF scaled = QSizeF(thumbnail.size()).scaled(QSizeF(photo, photo) * ratio,
                                                  Qt::KeepAspectRatioByExpanding);
    const QRectF target(frame.center().x() - scaled.width() / ratio / 2,
                        frame.center().y() - scaled.height() / ratio / 2, scaled.width() / ratio,
                        scaled.height() / ratio);
    painter.drawPixmap(target, thumbnail, thumbnail.rect());
    painter.restore();
    painter.setPen(QPen(Qt::white, 2.5));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(frame, 8, 8);
    if (!count.isEmpty()) {
        QFont bold = font;
        bold.setBold(true);
        bold.setPixelSize(11);
        painter.setFont(bold);
        const qreal width = qMax<qreal>(20, QFontMetricsF(bold).horizontalAdvance(count) + 10);
        const QRectF badge(size - width - 1, 1, width, 18);
        painter.setPen(QPen(Qt::white, 1.5));
        painter.setBrush(accent);
        painter.drawRoundedRect(badge, 9, 9);
        painter.setPen(Qt::white);
        painter.drawText(badge, Qt::AlignCenter, count);
    }
    return image;
}

} // namespace

PhotoMarkers::PhotoMarkers(MapView *map, ImmichClient *client, ThemeManager *themeManager,
                           QObject *parent)
    : QObject(parent)
    , m_map(map)
    , m_client(client)
    , m_themeManager(themeManager)
{
    // Pan/zoom fires viewChanged very often; regrouping every frame rebuilds every
    // MapLibre annotation and freezes the UI on large libraries.
    connect(m_map, &MapView::viewChanged, this, &PhotoMarkers::scheduleRegroup);
    connect(m_map, &MapView::clicked, this, [this](double latitude, double longitude) {
        const Placed *placed = placedAt(latitude, longitude);
        // The hidden photo alone is already where you are.
        if (placed && !(placed->members.size() == 1
                        && m_markers.at(placed->members.first()).marker.id == m_hiddenAsset))
            emit groupClicked(describe(*placed));
    });
    m_map->setDoubleClickHandler(
        [this](double latitude, double longitude) { return zoomTo(latitude, longitude); });

    m_thumbnailTimer.setSingleShot(true);
    m_thumbnailTimer.setInterval(120);
    connect(&m_thumbnailTimer, &QTimer::timeout, this, &PhotoMarkers::regroup);
    m_regroupTimer.setSingleShot(true);
    m_regroupTimer.setInterval(100);
    connect(&m_regroupTimer, &QTimer::timeout, this, &PhotoMarkers::regroup);
    connect(m_client, &ImmichClient::thumbnailLoaded, this,
            [this](const QString &assetId, const QPixmap &thumbnail) {
                if (!m_requestedThumbnails.contains(assetId) || thumbnail.isNull())
                    return;
                m_thumbnails.insert(assetId, thumbnail);
                if (!m_thumbnailTimer.isActive())
                    m_thumbnailTimer.start();
            });
    connect(m_themeManager, &ThemeManager::appearanceChanged, this, [this] {
        m_icons.clear(); // Redrawn in the new accent colour.
        regroup();
    });
}

void PhotoMarkers::setMarkers(const QList<ImmichMapMarker> &markers)
{
    m_markers.clear();
    m_markers.reserve(markers.size());
    for (const ImmichMapMarker &marker : markers) {
        Marker entry;
        entry.marker = marker;
        entry.x = (marker.longitude + 180.0) / 360.0;
        const double latitude = qBound(-85.05, marker.latitude, 85.05) * M_PI / 180.0;
        entry.y = (1.0 - std::log(std::tan(latitude) + 1.0 / std::cos(latitude)) / M_PI) / 2.0;
        m_markers.append(entry);
    }
    regroup();
}

void PhotoMarkers::fitAll(double maximumZoom)
{
    if (m_markers.isEmpty())
        return;
    double south = 90, north = -90, west = 180, east = -180;
    for (const Marker &entry : std::as_const(m_markers)) {
        south = qMin(south, entry.marker.latitude);
        north = qMax(north, entry.marker.latitude);
        west = qMin(west, entry.marker.longitude);
        east = qMax(east, entry.marker.longitude);
    }
    m_map->fitBounds(south, west, north, east, maximumZoom);
}

void PhotoMarkers::setSpacing(double spacing)
{
    m_spacing = spacing;
    regroup();
}

void PhotoMarkers::setPhotoLimit(int limit)
{
    m_photoLimit = limit;
    regroup();
}

void PhotoMarkers::setHiddenAsset(const QString &assetId)
{
    if (assetId == m_hiddenAsset)
        return;
    m_hiddenAsset = assetId;
    regroup();
}

QString PhotoMarkers::photoIcon(const QString &assetId, int count)
{
    const QString label = count == 1 ? QString() : countLabel(count);
    const QString name = QStringLiteral("photo-%1-%2").arg(assetId, label);
    if (!m_icons.contains(name)) {
        m_map->setIcon(name, thumbnailImage(m_thumbnails.value(assetId),
                                            m_themeManager->palette().accent, label,
                                            QApplication::font(), MapView::kIconPixelRatio));
        m_icons.insert(name);
    }
    return name;
}

QString PhotoMarkers::circleIcon(int count)
{
    const QString name = count == 1 ? QStringLiteral("photo-dot")
                                    : QStringLiteral("photo-group-%1").arg(countLabel(count));
    if (!m_icons.contains(name)) {
        const int diameter = count == 1   ? 16
                             : count < 10   ? 28
                             : count < 100  ? 34
                             : count < 1000 ? 40
                                            : 46;
        m_map->setIcon(name, circleImage(m_themeManager->palette().accent, diameter,
                                         count == 1 ? QString() : countLabel(count),
                                         QApplication::font(), MapView::kIconPixelRatio));
        m_icons.insert(name);
    }
    return name;
}

void PhotoMarkers::scheduleRegroup()
{
    // Restart so continuous pan/zoom only regroups after movement settles.
    m_regroupTimer.start();
}

void PhotoMarkers::regroup()
{
    m_regroupTimer.stop();
    if (!m_map->isReady())
        return;

    // Only what's on screen (plus a margin) needs markers.
    const QPointF topLeft = m_map->coordinateAt(QPointF(-m_spacing, -m_spacing));
    const QPointF bottomRight =
        m_map->coordinateAt(QPointF(m_map->width() + m_spacing, m_map->height() + m_spacing));
    const double north = topLeft.x(), west = topLeft.y();
    const double south = bottomRight.x(), east = bottomRight.y();
    const bool wraps = west > east; // Across the 180° meridian.

    const double cells = kTileSize * std::pow(2.0, m_map->zoom()) / m_spacing;
    QHash<qint64, int> placedIndex;
    QList<Placed> placed;
    int hiddenGroup = -1; // Where the hidden photo is; the caller marks that spot itself.
    QList<QPointF> sums;
    for (int i = 0; i < m_markers.size(); ++i) {
        const ImmichMapMarker &marker = m_markers.at(i).marker;
        if (marker.latitude > north || marker.latitude < south)
            continue;
        if (wraps ? (marker.longitude < west && marker.longitude > east)
                  : (marker.longitude < west || marker.longitude > east))
            continue;
        const qint64 cx = qint64(m_markers.at(i).x * cells);
        const qint64 cy = qint64(m_markers.at(i).y * cells);
        const qint64 key = (cx << 32) ^ cy;
        auto it = placedIndex.find(key);
        if (it == placedIndex.end()) {
            it = placedIndex.insert(key, int(placed.size()));
            placed.append(Placed{});
            sums.append(QPointF());
        }
        placed[*it].members.append(i);
        sums[*it] += QPointF(marker.latitude, marker.longitude);
        if (marker.id == m_hiddenAsset)
            hiddenGroup = *it;
    }

    // Only the biggest groups in view get a photo, so the map stays readable and
    // there aren't dozens of thumbnails to fetch around a busy place.
    QList<int> bySize(placed.size());
    std::iota(bySize.begin(), bySize.end(), 0);
    std::sort(bySize.begin(), bySize.end(), [&placed](int a, int b) {
        return placed.at(a).members.size() > placed.at(b).members.size();
    });
    QSet<int> withPhoto;
    for (int i = 0; i < qMin(int(bySize.size()), m_photoLimit); ++i)
        withPhoto.insert(bySize.at(i));

    QList<MapView::Symbol> symbols;
    symbols.reserve(placed.size());
    for (int g = 0; g < placed.size(); ++g) {
        Placed &group = placed[g];
        group.latitude = sums.at(g).x() / group.members.size();
        group.longitude = sums.at(g).y() / group.members.size();
        if (g == hiddenGroup)
            continue; // Still clickable, just not drawn.
        const int count = int(group.members.size());
        if (!withPhoto.contains(g)) {
            symbols.append({group.latitude, group.longitude, circleIcon(count)});
            continue;
        }
        // Its first photo stands for the group; until its thumbnail is here, a circle.
        const QString &assetId = m_markers.at(group.members.first()).marker.id;
        if (m_thumbnails.contains(assetId)) {
            symbols.append({group.latitude, group.longitude, photoIcon(assetId, count)});
            continue;
        }
        if (!m_requestedThumbnails.contains(assetId)) {
            m_requestedThumbnails.insert(assetId);
            m_client->loadThumbnail(assetId);
        }
        symbols.append({group.latitude, group.longitude, circleIcon(count)});
    }
    m_placed = placed;
    m_map->setSymbols(symbols);
}

const PhotoMarkers::Placed *PhotoMarkers::placedAt(double latitude, double longitude) const
{
    const QPointF click = m_map->pixelFor(latitude, longitude);
    const Placed *hit = nullptr;
    double best = kReach * kReach;
    for (const Placed &group : std::as_const(m_placed)) {
        const QPointF delta = m_map->pixelFor(group.latitude, group.longitude) - click;
        const double distance = QPointF::dotProduct(delta, delta);
        if (distance < best) {
            best = distance;
            hit = &group;
        }
    }
    return hit;
}

// Double-click on a marker: one zoom step towards it, so groups split gradually.
bool PhotoMarkers::zoomTo(double latitude, double longitude)
{
    const Placed *hit = placedAt(latitude, longitude);
    if (!hit)
        return false; // Elsewhere MapLibre zooms in around the pointer.
    m_map->zoomAround(hit->latitude, hit->longitude, 1.0);
    return true;
}

PhotoMarkers::Group PhotoMarkers::describe(const Placed &placed) const
{
    Group group;
    double south = 90, north = -90, west = 180, east = -180;
    QHash<QString, int> cities;
    for (int index : placed.members) {
        const ImmichMapMarker &marker = m_markers.at(index).marker;
        group.assetIds.append(marker.id);
        south = qMin(south, marker.latitude);
        north = qMax(north, marker.latitude);
        west = qMin(west, marker.longitude);
        east = qMax(east, marker.longitude);
        if (!marker.city.isEmpty())
            ++cities[marker.city];
    }
    group.title = tr("Photos in this area");
    int mostPhotos = 0;
    for (auto it = cities.cbegin(); it != cities.cend(); ++it) {
        if (it.value() > mostPhotos) {
            mostPhotos = it.value();
            group.title = it.key();
        }
    }
    // A hair wider, so photos right on the edge stay inside.
    constexpr double pad = 0.00005;
    group.bbox = QStringLiteral("%1,%2,%3,%4")
                     .arg(west - pad, 0, 'f', 6)
                     .arg(south - pad, 0, 'f', 6)
                     .arg(east + pad, 0, 'f', 6)
                     .arg(north + pad, 0, 'f', 6);
    return group;
}

} // namespace Aurora
