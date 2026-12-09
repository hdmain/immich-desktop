#pragma once

#include "core/ImmichTypes.h"

#include <QDialog>
#include <QPointF>

#include <optional>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTimer;

namespace Aurora {

class ImmichClient;
class MapView;
class ThemeManager;

// Picks a place for one photo or a selection: search Immich's places, type or
// paste coordinates, or (in builds with maps) click on the map.
class LocationDialog final : public QDialog {
    Q_OBJECT

public:
    // Asks where these photos were taken and saves it.
    static void editLocation(ImmichClient *client, ThemeManager *themeManager,
                             const QStringList &assetIds, QWidget *parent);
    static void editLocation(ImmichClient *client, ThemeManager *themeManager,
                             const ImmichAssetDetails &details, QWidget *parent);

private:
    LocationDialog(ImmichClient *client, ThemeManager *themeManager, int photoCount,
                   QWidget *parent);
    static void run(ImmichClient *client, ThemeManager *themeManager, const QStringList &assetIds,
                    QWidget *parent, const std::optional<QPointF> &current, bool currentKnown);
    void choose(double latitude, double longitude, bool moveMap);
    void setOriginalLocation(const QPointF &original);
    void showPlaces(const QString &name, const QList<ImmichPlaceMatch> &places);

    ImmichClient *m_client;
    QLineEdit *m_search;
    QListWidget *m_results;
    QLineEdit *m_coordinates;
    QPushButton *m_save;
    QPushButton *m_reset;
    QTimer *m_searchTimer;
    MapView *m_map = nullptr;
    std::optional<QPointF> m_original;
    bool m_hasLocation = false;
    double m_latitude = 0.0;
    double m_longitude = 0.0;
};

} // namespace Aurora
