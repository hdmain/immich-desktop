#include "ui/pages/MapPage.h"

#include "core/ImmichClient.h"
#include "ui/IconUtils.h"
#include "ui/widgets/MapView.h"
#include "ui/widgets/PhotoMarkers.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace Aurora {

MapPage::MapPage(ThemeManager *themeManager, ImmichClient *client, QWidget *parent)
    : QWidget(parent)
    , m_client(client)
    , m_map(new MapView(client, themeManager, MapView::Mode::Preview, this))
    , m_markers(new PhotoMarkers(m_map, client, themeManager, this))
    , m_status(new QLabel(this))
    , m_favoritesOnly(new QCheckBox(tr("Favorites only"), this))
    , m_includeArchived(new QCheckBox(tr("Include archived"), this))
    , m_refresh(new QPushButton(tr("Refresh"), this))
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *toolbar = new QWidget(this);
    auto *toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(16, 12, 16, 10);
    toolbarLayout->setSpacing(12);
    auto *headingColumn = new QVBoxLayout;
    headingColumn->setSpacing(2);
    auto *heading = new QLabel(tr("Map"), toolbar);
    heading->setProperty("heading", true);
    m_status->setProperty("subheading", true);
    headingColumn->addWidget(heading);
    headingColumn->addWidget(m_status);
    toolbarLayout->addLayout(headingColumn, 1);
    for (QCheckBox *filter : {m_favoritesOnly, m_includeArchived}) {
        filter->setCursor(Qt::PointingHandCursor);
        toolbarLayout->addWidget(filter);
        connect(filter, &QCheckBox::toggled, this, &MapPage::reload);
    }
    configureActionButton(m_refresh, QStringLiteral(":/icons/refresh-cw.svg"));
    setActionButtonLabel(m_refresh, QString());
    m_refresh->setToolTip(tr("Refresh"));
    m_refresh->setAccessibleName(tr("Refresh"));
    toolbarLayout->addWidget(m_refresh);
    root->addWidget(toolbar);
    root->addWidget(m_map, 1);

    connect(m_refresh, &QPushButton::clicked, this, &MapPage::reload);
    connect(m_markers, &PhotoMarkers::groupClicked, this, [this](const PhotoMarkers::Group &group) {
        if (group.assetIds.size() == 1) {
            // Markers only carry ids; the viewer looks up the rest.
            ImmichAsset asset;
            asset.id = group.assetIds.first();
            emit openRequested({asset}, 0);
        } else {
            emit areaRequested(group.title, group.bbox);
        }
    });
    // The first time, show where the photos are, once the map can zoom.
    connect(m_map, &MapView::viewChanged, this, [this] {
        if (!m_fitted && !m_markers->isEmpty()) {
            m_fitted = true;
            m_markers->fitAll();
        }
    });
    connect(m_client, &ImmichClient::mapMarkersLoaded, this,
            [this](const QList<ImmichMapMarker> &markers, bool favoritesOnly, bool includeArchived) {
                if (favoritesOnly == m_favoritesOnly->isChecked()
                    && includeArchived == m_includeArchived->isChecked())
                    showMarkers(markers);
            });
    connect(m_client, &ImmichClient::mapMarkersFailed, this, [this](const QString &message) {
        m_loading = false;
        m_status->setText(tr("Couldn't load the map: %1").arg(message));
    });
    // Moved photos move on the map too, once things settle.
    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(1500);
    connect(&m_reloadTimer, &QTimer::timeout, this, &MapPage::reload);
    connect(m_client, &ImmichClient::locationChanged, this, [this] {
        if (m_loaded)
            m_reloadTimer.start();
    });
}

void MapPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_loaded || m_loading)
        return;
    // The info panel's map may have fetched these already.
    if (m_client->hasMapMarkers() && !m_favoritesOnly->isChecked()
        && !m_includeArchived->isChecked())
        showMarkers(m_client->mapMarkers());
    else
        reload();
}

void MapPage::reload()
{
    if (!m_client->isConfigured())
        return;
    m_loading = true;
    m_status->setText(tr("Loading photos…"));
    m_client->loadMapMarkers(m_favoritesOnly->isChecked(), m_includeArchived->isChecked());
}

void MapPage::showMarkers(const QList<ImmichMapMarker> &markers)
{
    m_loading = false;
    m_loaded = true;
    m_status->setText(markers.isEmpty() ? tr("No photos with a location")
                                        : tr("%n photo(s) with a location", nullptr,
                                             int(markers.size())));
    m_markers->setMarkers(markers);
    if (!m_fitted && !markers.isEmpty() && m_map->isReady()) {
        m_fitted = true;
        m_markers->fitAll();
    }
}

} // namespace Aurora
