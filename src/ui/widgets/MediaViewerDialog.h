#pragma once

#include "core/ImmichClient.h"

#include <QDialog>
#include <QHash>

#include <functional>

class QPushButton;
class QTimer;
class QStackedWidget;

namespace Aurora {

class AnimatedButton;
class AssetInfoPanel;
class ThemeManager;
class VideoPlayerWidget;
class ZoomPanWidget;

class MediaViewerDialog final : public QDialog {
    Q_OBJECT

public:
    // Returns the asset `step` positions away from `assetId`, or an empty asset.
    using NeighborProvider = std::function<ImmichAsset(const QString &assetId, int step)>;
    static NeighborProvider neighborsIn(const QList<ImmichAsset> &assets);

    MediaViewerDialog(ThemeManager *themeManager, ImmichClient *client,
                      const ImmichAsset &asset, NeighborProvider neighbors,
                      QWidget *parent = nullptr);

    void updateNavigation();
    void setInfoPanelVisible(bool visible);
    void setTrashMode(bool trashMode);

signals:
    // Copy at full size, which the page does; the preview is copied right here.
    void copyRequested(const Aurora::ImmichAsset &asset);
    void downloadRequested(const Aurora::ImmichAsset &asset);
    void trashRequested(const Aurora::ImmichAsset &asset);
    void deleteRequested(const Aurora::ImmichAsset &asset);
    void restoreRequested(const Aurora::ImmichAsset &asset);
    void personRequested(const Aurora::ImmichPerson &person);
    void placeRequested(const QString &city);
    void dateRequested(const QDate &date);
    void albumRequested(const Aurora::ImmichAlbum &album);
    void tagRequested(const Aurora::ImmichTag &tag);
    void folderRequested(const QString &path, const QString &title);
    void mapAreaRequested(const QString &title, const QString &bbox);

private:
    // Each place visited from the map, so Back can return to where you were.
    struct TrailStep {
        ImmichAsset asset;
        NeighborProvider neighbors;
    };
    void followTrail(const QStringList &assetIds, const QString &title, const QString &bbox);
    void goBack();
    void setAsset(const ImmichAsset &asset, bool autoplay = false);
    void step(int direction);
    void handleAssetsDeleted(const QStringList &assetIds);
    void updateFavoriteButton();
    void copyPhoto();

    ImmichClient *m_client;
    NeighborProvider m_neighbors;
    ImmichAsset m_asset;
    QPixmap m_shownPreview; // What's on screen; Copy puts it on the clipboard.
    QString m_copyPendingId; // Copy was asked for before the preview arrived.
    QString m_copyPendingName;
    ImmichAsset m_previousAsset;
    ImmichAsset m_nextAsset;
    int m_lastDirection = 1;
    QList<TrailStep> m_trail;
    QStackedWidget *m_stack;
    ZoomPanWidget *m_preview;
    VideoPlayerWidget *m_videoPlayer;
    QPushButton *m_backButton;
    QPushButton *m_previousButton;
    QPushButton *m_nextButton;
    QPushButton *m_copyButton;
    QPushButton *m_shareButton;
    QPushButton *m_trashButton;
    QPushButton *m_restoreButton;
    AnimatedButton *m_favoriteButton;
    QTimer *m_viewTimer;
    // Favorites changed while the viewer is open, so stepping back shows them.
    QHash<QString, bool> m_favoriteChanges;
    bool m_trashMode = false;
    QPushButton *m_infoButton;
    AssetInfoPanel *m_infoPanel;
};

} // namespace Aurora
