#include "ui/widgets/LocationDialog.h"

#include "core/AppSettings.h"
#include "core/ImmichClient.h"
#include "ui/widgets/Toast.h"
#ifdef IMMICH_HAVE_MAP
#include "ui/widgets/MapView.h"
#endif

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>

namespace Aurora {

namespace {

// "64.1466, -21.9426", as copied from most map sites; a space or ; works as the
// separator, and decimal commas too ("64,1466; -21,9426").
bool parseCoordinates(const QString &text, double *latitude, double *longitude)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(^\s*(-?\d+(?:[.,]\d+)?)\s*[,; ]\s*(-?\d+(?:[.,]\d+)?)\s*$)"));
    const QRegularExpressionMatch match = pattern.match(text);
    if (!match.hasMatch())
        return false;
    bool okLat = false;
    bool okLon = false;
    const double lat = match.captured(1).replace(u',', u'.').toDouble(&okLat);
    const double lon = match.captured(2).replace(u',', u'.').toDouble(&okLon);
    if (!okLat || !okLon || lat < -90 || lat > 90 || lon < -180 || lon > 180)
        return false;
    *latitude = lat;
    *longitude = lon;
    return true;
}

QString formatCoordinates(double latitude, double longitude)
{
    return QStringLiteral("%1, %2").arg(latitude, 0, 'f', 6).arg(longitude, 0, 'f', 6);
}

} // namespace

LocationDialog::LocationDialog(ImmichClient *client, ThemeManager *themeManager, int photoCount,
                               QWidget *parent)
    : QDialog(parent)
    , m_client(client)
    , m_search(new QLineEdit(this))
    , m_results(new QListWidget(this))
    , m_coordinates(new QLineEdit(this))
    , m_save(nullptr)
    , m_reset(nullptr)
    , m_searchTimer(new QTimer(this))
{
    setWindowTitle(photoCount > 1 ? tr("Set location for %n photos", nullptr, photoCount)
                                  : tr("Set location"));

    auto *layout = new QVBoxLayout(this);
    m_search->setPlaceholderText(tr("Search for a city or town"));
    m_search->setClearButtonEnabled(true);
    layout->addWidget(m_search);
    m_results->hide();
    m_results->setMaximumHeight(140);
    layout->addWidget(m_results);

    auto *hint = new QLabel(this);
#ifdef IMMICH_HAVE_MAP
    m_map = new MapView(client, themeManager, MapView::Mode::Picker, this);
    m_map->setMinimumSize(560, 360);
    m_map->showWorld();
    layout->addWidget(m_map, 1);
    connect(m_map, &MapView::clicked, this,
            [this](double latitude, double longitude) { choose(latitude, longitude, false); });
    hint->setText(tr("Click the map to place the pin, or search or paste coordinates."));
#else
    Q_UNUSED(themeManager);
    hint->setText(tr("Search for a place, or paste coordinates (latitude, longitude)."));
#endif
    hint->setProperty("subheading", true);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto *coordinatesRow = new QHBoxLayout;
    coordinatesRow->addWidget(new QLabel(tr("Coordinates"), this));
    m_coordinates->setPlaceholderText(QStringLiteral("64.146600, -21.942600"));
    coordinatesRow->addWidget(m_coordinates, 1);
    layout->addLayout(coordinatesRow);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    m_save = buttons->button(QDialogButtonBox::Save);
    m_save->setEnabled(false);
    m_reset = buttons->addButton(tr("Reset to original"), QDialogButtonBox::ResetRole);
    m_reset->setToolTip(tr("Put the pin back where Immich had it before it was first changed here"));
    m_reset->hide();
    connect(m_reset, &QPushButton::clicked, this, [this] {
        if (m_original)
            choose(m_original->x(), m_original->y(), true);
    });
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(350);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
        // Coordinates pasted into the search box work too.
        double latitude = 0;
        double longitude = 0;
        if (parseCoordinates(text, &latitude, &longitude)) {
            m_results->hide();
            choose(latitude, longitude, true);
            return;
        }
        if (text.trimmed().size() < 2) {
            m_searchTimer->stop();
            m_results->hide();
            return;
        }
        m_searchTimer->start();
    });
    connect(m_searchTimer, &QTimer::timeout, this,
            [this] { m_client->searchPlaces(m_search->text()); });
    connect(m_client, &ImmichClient::placesFound, this, &LocationDialog::showPlaces);
    connect(m_client, &ImmichClient::placesSearchFailed, this,
            [this](const QString &name, const QString &message) {
                if (name != m_search->text())
                    return;
                m_results->clear();
                m_results->addItem(tr("Search failed: %1").arg(message));
                m_results->show();
            });
    connect(m_results, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        const QVariant position = item->data(Qt::UserRole);
        if (position.isValid())
            choose(position.toPointF().x(), position.toPointF().y(), true);
    });
    connect(m_results, &QListWidget::itemClicked, m_results, &QListWidget::itemActivated);
    connect(m_coordinates, &QLineEdit::textEdited, this, [this](const QString &text) {
        double latitude = 0;
        double longitude = 0;
        const bool valid = parseCoordinates(text, &latitude, &longitude);
        if (valid) {
            m_hasLocation = true;
            m_latitude = latitude;
            m_longitude = longitude;
#ifdef IMMICH_HAVE_MAP
            m_map->setLocation(latitude, longitude, 12.0);
#endif
        }
        m_save->setEnabled(valid);
    });
}

void LocationDialog::editLocation(ImmichClient *client, ThemeManager *themeManager,
                                  const QStringList &assetIds, QWidget *parent)
{
    if (assetIds.size() != 1) {
        run(client, themeManager, assetIds, parent, std::nullopt, false);
        return;
    }
    // Look up where the photo is now, so the map starts there and Reset knows it.
    auto *guard = new QObject(client);
    const QString id = assetIds.first();
    const QPointer<QWidget> owner = parent;
    connect(client, &ImmichClient::assetDetailsLoaded, guard,
            [client, themeManager, guard, id, owner](const ImmichAssetDetails &details) {
                if (details.asset.id != id)
                    return;
                guard->deleteLater();
                if (owner)
                    editLocation(client, themeManager, details, owner);
            });
    connect(client, &ImmichClient::assetDetailsFailed, guard,
            [client, themeManager, guard, id, owner](const QString &assetId) {
                if (assetId != id)
                    return;
                guard->deleteLater();
                if (owner)
                    run(client, themeManager, {id}, owner, std::nullopt, false);
            });
    client->fetchAssetDetails(id);
}

void LocationDialog::editLocation(ImmichClient *client, ThemeManager *themeManager,
                                  const ImmichAssetDetails &details, QWidget *parent)
{
    run(client, themeManager, {details.asset.id}, parent,
        details.hasLocation ? std::optional<QPointF>(QPointF(details.latitude, details.longitude))
                            : std::nullopt,
        true);
}

void LocationDialog::run(ImmichClient *client, ThemeManager *themeManager,
                         const QStringList &assetIds, QWidget *parent,
                         const std::optional<QPointF> &current, bool currentKnown)
{
    if (assetIds.isEmpty())
        return;
    const bool single = assetIds.size() == 1;
    const std::optional<QPointF> original =
        single ? AppSettings().loadOriginalLocation(assetIds.first()) : std::nullopt;

    LocationDialog dialog(client, themeManager, int(assetIds.size()), parent);
    if (current)
        dialog.choose(current->x(), current->y(), true);
    if (original)
        dialog.setOriginalLocation(*original);
    if (dialog.exec() != QDialog::Accepted || !dialog.m_hasLocation)
        return;
    const QPointF chosen(dialog.m_latitude, dialog.m_longitude);

    // Note where Immich had them before the first change from here. A bulk edit
    // doesn't know, so those photos can't be reset later.
    {
        AppSettings settings;
        for (const QString &id : assetIds) {
            if (!settings.hasOriginalLocation(id))
                settings.saveOriginalLocation(id, single && currentKnown ? current : std::nullopt);
        }
    }

    // One answer per save; the guard drops both connections once it arrives.
    auto *guard = new QObject(client);
    const QPointer<QWidget> window = parent ? parent->window() : nullptr;
    const int count = int(assetIds.size());
    connect(client, &ImmichClient::locationChanged, guard,
            [guard, window, assetIds, count, original, chosen](const QStringList &changed) {
                if (changed != assetIds)
                    return;
                guard->deleteLater();
                const bool restored = original && qAbs(original->x() - chosen.x()) < 1e-6
                                      && qAbs(original->y() - chosen.y()) < 1e-6;
                if (restored)
                    AppSettings().removeOriginalLocation(assetIds.first());
                if (window)
                    Toast::showInfo(window, restored ? tr("Location reset")
                                            : count > 1
                                                ? tr("Location set for %n photos", nullptr, count)
                                                : tr("Location saved"));
            });
    connect(client, &ImmichClient::locationFailed, guard,
            [guard, window, assetIds](const QStringList &failed, const QString &message) {
                if (failed != assetIds)
                    return;
                guard->deleteLater();
                if (window)
                    Toast::showMessage(window, message);
            });
    client->setLocation(assetIds, chosen.x(), chosen.y());
}

void LocationDialog::setOriginalLocation(const QPointF &original)
{
    m_original = original;
    m_reset->show();
}

void LocationDialog::choose(double latitude, double longitude, bool moveMap)
{
    m_hasLocation = true;
    m_latitude = latitude;
    m_longitude = longitude;
    m_coordinates->setText(formatCoordinates(latitude, longitude));
    m_save->setEnabled(true);
#ifdef IMMICH_HAVE_MAP
    if (moveMap)
        m_map->setLocation(latitude, longitude, 12.0);
    else
        m_map->setMarker(latitude, longitude);
#else
    Q_UNUSED(moveMap);
#endif
}

void LocationDialog::showPlaces(const QString &name, const QList<ImmichPlaceMatch> &places)
{
    if (name != m_search->text())
        return;
    m_results->clear();
    for (const ImmichPlaceMatch &place : places) {
        auto *item = new QListWidgetItem(
            place.region.isEmpty() ? place.name
                                   : QStringLiteral("%1 · %2").arg(place.name, place.region),
            m_results);
        item->setData(Qt::UserRole, QPointF(place.latitude, place.longitude));
    }
    if (places.isEmpty())
        m_results->addItem(tr("No places found"));
    m_results->show();
}

} // namespace Aurora
