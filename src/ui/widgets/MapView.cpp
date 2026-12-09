#include "ui/widgets/MapView.h"

#include "core/ImmichClient.h"
#include "core/ThemeManager.h"
#include "ui/IconUtils.h"

#include <QMapLibre/Map>
#include <QMapLibre/Settings>
#include <QMapLibre/Types>
#include <QMapLibreWidgets/GLWidget>

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFrame>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QOpenGLContext>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace Aurora {

namespace {

const QString kMarkerIcon = QStringLiteral("immich-marker");

QMapLibre::Settings mapSettings()
{
    QMapLibre::Settings settings;
    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QDir().mkpath(cacheDir);
    settings.setCacheDatabasePath(QDir(cacheDir).filePath(QStringLiteral("map-tiles.db")));
    settings.setCacheDatabaseMaximumSize(100 * 1024 * 1024);
    settings.setClientName(QStringLiteral("immich-desktop"));
    settings.setClientVersion(QApplication::applicationVersion());
    return settings;
}

// The tip sits at the image's centre, where MapLibre anchors icons.
QImage markerImage(const QColor &color, qreal ratio)
{
    constexpr qreal scale = 1.2; // Drawn on a 28 x 68 grid, shown a little bigger.
    const QSize size = QSizeF(28 * scale, 68 * scale).toSize();
    QImage image(size * ratio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(scale, scale);
    const QPointF tip(14, 34);
    QPainterPath pin;
    pin.moveTo(tip);
    pin.cubicTo(QPointF(10, 26), QPointF(3, 20), QPointF(3, 13));
    pin.arcTo(QRectF(3, 2, 22, 22), 180, -180);
    pin.cubicTo(QPointF(25, 20), QPointF(18, 26), tip);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 60));
    painter.drawEllipse(tip, 4.5, 2);
    painter.setPen(QPen(Qt::white, 2));
    painter.setBrush(color);
    painter.drawPath(pin);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawEllipse(QPointF(14, 13), 4, 4);
    return image;
}

QColor parseStyleColor(const QString &text)
{
    if (text.startsWith(u'#'))
        return QColor::fromString(text);
    static const QRegularExpression function(
        QStringLiteral(R"(^(rgba?|hsla?)\(\s*([\d.]+)%?\s*,\s*([\d.]+)%?\s*,\s*([\d.]+)%?\s*(?:,\s*([\d.]+)\s*)?\)$)"));
    const QRegularExpressionMatch match = function.match(text.trimmed());
    if (!match.hasMatch())
        return {};
    const double a = match.captured(5).isEmpty() ? 1.0 : match.captured(5).toDouble();
    if (match.captured(1).startsWith(u'r'))
        return QColor::fromRgbF(match.captured(2).toDouble() / 255, match.captured(3).toDouble() / 255,
                                match.captured(4).toDouble() / 255, a);
    return QColor::fromHslF(match.captured(2).toDouble() / 360, match.captured(3).toDouble() / 100,
                            match.captured(4).toDouble() / 100, a);
}

QColor mix(const QColor &from, const QColor &to, double amount)
{
    amount = qBound(0.0, amount, 1.0);
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * amount,
                            from.greenF() + (to.greenF() - from.greenF()) * amount,
                            from.blueF() + (to.blueF() - from.blueF()) * amount);
}

// Immich's light style uses near-white land (#e2dfda), white roads and darker
// grey buildings, borders and labels. Keep that order of light and dark, but
// between the theme's panel and text colours; water takes a tint of the accent.
QColor themedColor(const QColor &original, const QString &property, bool water,
                   const ThemePalette &palette)
{
    constexpr double land = 0.87;
    const double lightness = original.lightnessF();
    QColor color;
    if (property == QStringLiteral("text-halo-color"))
        color = palette.panel;
    else if (water && property == QStringLiteral("text-color"))
        color = mix(palette.text, palette.accent, 0.55);
    else if (water)
        color = mix(palette.panel, palette.accent, 0.3);
    else if (lightness > land)
        color = mix(palette.panel, palette.text, (lightness - land) / (1 - land) * 0.16);
    else
        color = mix(palette.panel, palette.text, 0.06 + (land - lightness) / (land - 0.3) * 0.8);
    color.setAlphaF(original.alphaF());
    return color;
}

QJsonValue recolor(const QJsonValue &value, const QString &property, bool water,
                   const ThemePalette &palette)
{
    if (value.isString()) {
        const QColor original = parseStyleColor(value.toString());
        if (!original.isValid())
            return value;
        const QColor color = themedColor(original, property, water, palette);
        return QStringLiteral("rgba(%1, %2, %3, %4)")
            .arg(color.red())
            .arg(color.green())
            .arg(color.blue())
            .arg(color.alphaF(), 0, 'f', 3);
    }
    if (value.isArray()) {
        QJsonArray array = value.toArray();
        for (qsizetype i = 0; i < array.size(); ++i)
            array[i] = recolor(array.at(i), property, water, palette);
        return array;
    }
    return value;
}

QByteArray themedStyle(const QByteArray &styleJson, const ThemePalette &palette)
{
    QJsonObject style = QJsonDocument::fromJson(styleJson).object();
    QJsonArray layers = style.value(QStringLiteral("layers")).toArray();
    for (qsizetype i = 0; i < layers.size(); ++i) {
        QJsonObject layer = layers.at(i).toObject();
        const bool water = layer.value(QStringLiteral("source-layer")).toString() == QStringLiteral("water")
                           || layer.value(QStringLiteral("id")).toString() == QStringLiteral("background");
        QJsonObject paint = layer.value(QStringLiteral("paint")).toObject();
        for (auto it = paint.begin(); it != paint.end(); ++it) {
            if (it.key().endsWith(QStringLiteral("-color")))
                it.value() = recolor(it.value(), it.key(), water, palette);
        }
        layer.insert(QStringLiteral("paint"), paint);
        layers[i] = layer;
    }
    style.insert(QStringLiteral("layers"), layers);
    return QJsonDocument(style).toJson(QJsonDocument::Compact);
}

// Styles fetched once per run and shared by every map.
QHash<QString, QByteArray> &styleCache()
{
    static QHash<QString, QByteArray> cache;
    return cache;
}

QNetworkAccessManager *styleNetwork()
{
    static QPointer<QNetworkAccessManager> network;
    if (!network)
        network = new QNetworkAccessManager(QApplication::instance());
    return network;
}

} // namespace

// Filters MapLibre's mouse handling (its widget can't be subclassed from outside
// the library): no rotating or tilting, and clicks reported to the MapView.
class MapCanvas final : public QObject {
public:
    MapCanvas(MapView *view, bool waitForDoubleClick)
        : QObject(view)
        , m_view(view)
        , m_widget(new QMapLibre::GLWidget(mapSettings()))
        , m_clickTimer(new QTimer(this))
    {
        m_widget->setParent(view);
        m_widget->setCursor(waitForDoubleClick ? Qt::OpenHandCursor : Qt::CrossCursor);
        m_widget->installEventFilter(this);
        m_clickTimer->setSingleShot(true);
        m_clickTimer->setInterval(waitForDoubleClick ? QApplication::doubleClickInterval() : 0);
        connect(m_clickTimer, &QTimer::timeout, this, [this] {
            emit m_view->clicked(m_clickAt.first, m_clickAt.second);
        });
        // The map only exists once the widget has drawn (and is made anew if its
        // GL context is), so notice a new one after each frame.
        connect(m_widget, &QOpenGLWidget::frameSwapped, this, [this] {
            if (m_widget->map() && m_widget->map() != m_knownMap) {
                m_knownMap = m_widget->map();
                m_view->mapReady();
            }
        });
    }

    QMapLibre::GLWidget *widget() const { return m_widget; }
    QMapLibre::Map *map() const { return m_widget->map(); }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched != m_widget || !m_widget->map())
            return false;
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton)
                return true;
            if (event->type() == QEvent::MouseButtonDblClick) {
                m_clickTimer->stop(); // A double-click zooms instead.
                m_doubleClicked = true; // Its release isn't a click either.
                const QMapLibre::Coordinate coordinate =
                    m_widget->map()->coordinateForPixel(mouse->position());
                if (m_view->m_doubleClickHandler
                    && m_view->m_doubleClickHandler(coordinate.first, coordinate.second))
                    return true;
            }
            m_pressPos = mouse->position();
            m_moved = false;
            return false;
        }
        case QEvent::MouseMove: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (!(mouse->buttons() & Qt::LeftButton))
                return true;
            if ((mouse->position() - m_pressPos).manhattanLength() > 4)
                m_moved = true;
            return (mouse->modifiers() & Qt::ShiftModifier) != 0;
        }
        case QEvent::MouseButtonRelease: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton && !m_moved && !m_doubleClicked) {
                m_clickAt = m_widget->map()->coordinateForPixel(mouse->position());
                m_clickTimer->start();
            }
            if (mouse->button() == Qt::LeftButton)
                m_doubleClicked = false;
            return true;
        }
        default:
            return false;
        }
    }

private:
    MapView *m_view;
    QMapLibre::GLWidget *m_widget;
    QTimer *m_clickTimer;
    QMapLibre::Coordinate m_clickAt;
    bool m_doubleClicked = false;
    QMapLibre::Map *m_knownMap = nullptr;
    QPointF m_pressPos;
    bool m_moved = false;
};

bool MapView::isSupported()
{
    static const bool supported = [] {
        QOpenGLContext context;
        return context.create();
    }();
    return supported;
}

MapView::MapView(ImmichClient *client, ThemeManager *themeManager, Mode mode, QWidget *parent)
    : QWidget(parent)
    , m_client(client)
    , m_themeManager(themeManager)
    , m_attribution(new QLabel(this))
    , m_zoomButtons(new QFrame(this))
{
    if (!isSupported()) {
        auto *note = new QLabel(tr("Maps need OpenGL, which isn't available here."), this);
        note->setAlignment(Qt::AlignCenter);
        note->setWordWrap(true);
        note->setProperty("subheading", true);
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(note);
        m_attribution->hide();
        m_zoomButtons->hide();
        return;
    }
    m_canvas = new MapCanvas(this, mode == Mode::Preview);
    m_zoomButtons->setObjectName(QStringLiteral("mapButtons"));
    auto *zoomLayout = new QVBoxLayout(m_zoomButtons);
    zoomLayout->setContentsMargins(0, 0, 0, 0);
    zoomLayout->setSpacing(0);
    auto addZoomButton = [this, zoomLayout](const QString &text, const QString &name, double steps) {
        auto *button = new QPushButton(text, m_zoomButtons);
        button->setFixedSize(30, 30);
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(name);
        button->setAccessibleName(name);
        button->setAutoRepeat(true);
        connect(button, &QPushButton::clicked, this, [this, steps] { zoomBy(steps); });
        zoomLayout->addWidget(button);
    };
    addZoomButton(QStringLiteral("+"), tr("Zoom in"), 1.0);
    addZoomButton(QStringLiteral("−"), tr("Zoom out"), -1.0);
    styleButtons();
    m_zoomButtons->adjustSize();
    m_zoomButtons->raise();
    // OpenStreetMap's licence asks for this wherever its data is shown.
    m_attribution->setText(QStringLiteral("© OpenStreetMap"));
    m_attribution->setStyleSheet(QStringLiteral(
        "QLabel { background: rgba(255, 255, 255, 190); color: #333; font-size: 7.5pt;"
        " padding: 1px 4px; border-top-left-radius: 4px; }"));
    m_attribution->adjustSize();
    m_attribution->raise();
    connect(m_client, &ImmichClient::mapStyleChanged, this, &MapView::applyStyle);
    connect(m_themeManager, &ThemeManager::appearanceChanged, this, [this] {
        styleButtons();
        if (!m_ready)
            return;
        addMarkerIcon();
        applyStyle();
    });
}

MapView::~MapView() = default;

void MapView::setLocation(double latitude, double longitude, double zoom)
{
    m_latitude = latitude;
    m_longitude = longitude;
    m_zoom = zoom;
    if (m_ready)
        m_canvas->map()->setCoordinateZoom({latitude, longitude}, zoom);
    setMarker(latitude, longitude);
}

void MapView::setMarker(double latitude, double longitude)
{
    m_hasMarker = true;
    m_markerLatitude = latitude;
    m_markerLongitude = longitude;
    applyMarker();
}

void MapView::showWorld()
{
    m_latitude = 20.0;
    m_longitude = 0.0;
    m_zoom = 1.0;
    if (m_ready)
        m_canvas->map()->setCoordinateZoom({m_latitude, m_longitude}, m_zoom);
}

void MapView::mapReady()
{
    // Runs again if the GL context is recreated (e.g. moved to another window).
    m_ready = true;
    m_appliedStyle.clear();
    m_markerAdded = false;
    addMarkerIcon();
    QMapLibre::Map *map = m_canvas->map();
    for (auto it = m_icons.cbegin(); it != m_icons.cend(); ++it)
        map->addAnnotationIcon(it.key(), it.value());
    m_symbolIds.clear();
    map->setCoordinateZoom({m_latitude, m_longitude}, m_zoom);
    connect(map, &QMapLibre::Map::mapChanged, this, [this](QMapLibre::Map::MapChange change) {
        if (change == QMapLibre::Map::MapChangeRegionDidChange
            || change == QMapLibre::Map::MapChangeRegionDidChangeAnimated)
            emit viewChanged();
    });
    applyStyle();
    applyMarker();
    applySymbols();
    emit viewChanged();
}

void MapView::addMarkerIcon()
{
    m_canvas->map()->addAnnotationIcon(
        kMarkerIcon, markerImage(m_themeManager->palette().accent, kIconPixelRatio));
}

void MapView::applyStyle()
{
    if (!m_ready)
        return;
    const ThemePalette &palette = m_themeManager->palette();
    if (!m_themeManager->themedMaps()) {
        const QString url = m_client->mapStyleUrl(palette.background.lightness() < 128);
        if (url != m_appliedStyle) {
            m_appliedStyle = url;
            m_canvas->map()->setStyleUrl(url);
        }
        return;
    }

    // Recolour Immich's light style, the one whose colours the mapping assumes.
    const QString url = m_client->mapStyleUrl(false);
    const QString key = QStringLiteral("themed:%1:%2%3%4").arg(
        url, palette.panel.name(), palette.text.name(), palette.accent.name());
    if (key == m_appliedStyle)
        return;
    if (styleCache().contains(url)) {
        m_appliedStyle = key;
        m_canvas->map()->setStyleJson(QString::fromUtf8(themedStyle(styleCache().value(url), palette)));
        return;
    }
    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("immich-desktop/%1").arg(QApplication::applicationVersion()));
    QNetworkReply *reply = styleNetwork()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
        reply->deleteLater();
        if (reply->error() == QNetworkReply::NoError) {
            styleCache().insert(url, reply->readAll());
            applyStyle();
        } else if (m_appliedStyle.isEmpty()) {
            // Better Immich's colours than no map.
            m_appliedStyle = url;
            m_canvas->map()->setStyleUrl(url);
        }
    });
}

void MapView::applyMarker()
{
    if (!m_ready)
        return;
    QMapLibre::Map *map = m_canvas->map();
    if (!m_hasMarker) {
        if (m_markerAdded)
            map->removeAnnotation(m_markerId);
        m_markerAdded = false;
        return;
    }
    QMapLibre::SymbolAnnotation marker;
    marker.geometry = {m_markerLatitude, m_markerLongitude};
    marker.icon = kMarkerIcon;
    const QVariant annotation = QVariant::fromValue(marker);
    if (m_markerAdded) {
        map->updateAnnotation(m_markerId, annotation);
    } else {
        m_markerId = map->addAnnotation(annotation);
        m_markerAdded = true;
    }
}

void MapView::setIcon(const QString &name, const QImage &image)
{
    m_icons.insert(name, image);
    if (m_ready)
        m_canvas->map()->addAnnotationIcon(name, image);
}

void MapView::setSymbols(const QList<Symbol> &symbols)
{
    if (symbols.size() == m_symbols.size()) {
        bool same = true;
        for (int i = 0; i < symbols.size(); ++i) {
            const Symbol &a = symbols.at(i);
            const Symbol &b = m_symbols.at(i);
            if (a.icon != b.icon || !qFuzzyCompare(a.latitude + 1.0, b.latitude + 1.0)
                || !qFuzzyCompare(a.longitude + 1.0, b.longitude + 1.0)) {
                same = false;
                break;
            }
        }
        if (same)
            return;
    }
    m_symbols = symbols;
    applySymbols();
}

void MapView::applySymbols()
{
    if (!m_ready)
        return;
    QMapLibre::Map *map = m_canvas->map();
    for (quint32 id : std::as_const(m_symbolIds))
        map->removeAnnotation(id);
    m_symbolIds.clear();
    for (const Symbol &symbol : std::as_const(m_symbols)) {
        QMapLibre::SymbolAnnotation annotation;
        annotation.geometry = {symbol.latitude, symbol.longitude};
        annotation.icon = symbol.icon;
        m_symbolIds.append(map->addAnnotation(QVariant::fromValue(annotation)));
    }
    // The marker goes back on last, so it's drawn over the symbols.
    if (m_markerAdded) {
        map->removeAnnotation(m_markerId);
        m_markerAdded = false;
        applyMarker();
    }
}

void MapView::fitBounds(double south, double west, double north, double east, double maximumZoom)
{
    if (!m_ready)
        return;
    QMapLibre::Map *map = m_canvas->map();
    const QMapLibre::CoordinateZoom fit = map->coordinateZoomForBounds({south, west}, {north, east});
    const double zoom = qMin(fit.second - 0.3, maximumZoom);
    m_latitude = fit.first.first;
    m_longitude = fit.first.second;
    m_zoom = zoom;
    map->setCoordinateZoom(fit.first, zoom);
}

double MapView::zoom() const
{
    return m_ready ? m_canvas->map()->zoom() : m_zoom;
}

QPointF MapView::pixelFor(double latitude, double longitude) const
{
    return m_ready ? m_canvas->map()->pixelForCoordinate({latitude, longitude}) : QPointF();
}

QPointF MapView::coordinateAt(const QPointF &pixel) const
{
    if (!m_ready)
        return {};
    const QMapLibre::Coordinate coordinate = m_canvas->map()->coordinateForPixel(pixel);
    return {coordinate.first, coordinate.second};
}

void MapView::setDoubleClickHandler(std::function<bool(double, double)> handler)
{
    m_doubleClickHandler = std::move(handler);
}

QPushButton *MapView::addCornerButton(const QString &iconResource, const QString &toolTip)
{
    m_cornerIcon = iconResource;
    m_cornerButton = new QPushButton(this);
    m_cornerButton->setObjectName(QStringLiteral("mapButtons"));
    m_cornerButton->setFixedSize(30, 30);
    m_cornerButton->setCursor(Qt::PointingHandCursor);
    m_cornerButton->setToolTip(toolTip);
    m_cornerButton->setAccessibleName(toolTip);
    m_cornerButton->move(10, 10);
    styleButtons();
    m_cornerButton->show();
    return m_cornerButton;
}

void MapView::zoomAround(double latitude, double longitude, double steps)
{
    if (!m_ready)
        return;
    QMapLibre::Map *map = m_canvas->map();
    map->scaleBy(std::pow(2.0, steps), map->pixelForCoordinate({latitude, longitude}));
    m_zoom = map->zoom();
    emit viewChanged();
}

void MapView::zoomBy(double steps)
{
    if (!m_ready)
        return;
    QMapLibre::Map *map = m_canvas->map();
    const double zoom = qBound(map->minimumZoom(), map->zoom() + steps, map->maximumZoom());
    m_zoom = zoom;
    map->setZoom(zoom);
    emit viewChanged();
}

// Over the map, so in the theme's panel colours rather than the button style.
void MapView::styleButtons()
{
    const ThemePalette &palette = m_themeManager->palette();
    const QString style =
        QStringLiteral("#mapButtons { background: %1; border: 1px solid %2; border-radius: 6px; }"
                       "#mapButtons QPushButton { background: transparent; border: none; color: %3;"
                       " font-size: 15pt; padding: 0; }"
                       "#mapButtons QPushButton:hover, QPushButton#mapButtons:hover"
                       " { background: %4; border-radius: 6px; }")
            .arg(palette.panel.name(), palette.border.name(), palette.text.name(),
                 palette.button.name());
    m_zoomButtons->setStyleSheet(style);
    if (m_cornerButton) {
        m_cornerButton->setStyleSheet(style);
        m_cornerButton->setIcon(QIcon(renderSvgIcon(m_cornerIcon, palette.text, QSize(16, 16),
                                                    devicePixelRatioF())));
    }
}

void MapView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_canvas)
        m_canvas->widget()->setGeometry(rect());
    m_zoomButtons->move(width() - m_zoomButtons->width() - 10, 10);
    m_attribution->move(width() - m_attribution->width(), height() - m_attribution->height());
}

} // namespace Aurora
