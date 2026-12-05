#pragma once

#include "core/ImmichTypes.h"

#include <QTimer>
#include <QWidget>

class QCheckBox;
class QLabel;
class QPushButton;

namespace Aurora {

class ImmichClient;
class MapView;
class PhotoMarkers;
class ThemeManager;

// Every geotagged photo on one map, like Immich's Map page. Only built with
// IMMICH_ENABLE_MAP.
class MapPage final : public QWidget {
    Q_OBJECT

public:
    MapPage(ThemeManager *themeManager, ImmichClient *client, QWidget *parent = nullptr);

signals:
    void openRequested(const QList<Aurora::ImmichAsset> &assets, int index);
    // bbox: west,south,east,north
    void areaRequested(const QString &title, const QString &bbox);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void reload();
    void showMarkers(const QList<ImmichMapMarker> &markers);

    ImmichClient *m_client;
    MapView *m_map;
    PhotoMarkers *m_markers;
    QLabel *m_status;
    QCheckBox *m_favoritesOnly;
    QCheckBox *m_includeArchived;
    QPushButton *m_refresh;
    QTimer m_reloadTimer;
    bool m_loaded = false;
    bool m_loading = false;
    bool m_fitted = false;
};

} // namespace Aurora
