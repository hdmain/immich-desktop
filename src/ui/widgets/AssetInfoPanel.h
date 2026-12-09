#pragma once

#include "core/ImmichClient.h"

#include <QDate>
#include <QFrame>
#include <QHash>

class QLabel;
class QPushButton;
class QShowEvent;
class QVBoxLayout;

namespace Aurora {

class MapView;
class PhotoMarkers;
class ThemeManager;

class AssetInfoPanel final : public QFrame {
    Q_OBJECT

public:
    AssetInfoPanel(ImmichClient *client, ThemeManager *themeManager, QWidget *parent = nullptr);

    void setAsset(const ImmichAsset &asset);

signals:
    void closeRequested();
    void personRequested(const Aurora::ImmichPerson &person);
    void placeRequested(const QString &city);
    void dateRequested(const QDate &date);
    void albumRequested(const Aurora::ImmichAlbum &album);
    void tagRequested(const Aurora::ImmichTag &tag);
    void folderRequested(const QString &path, const QString &title);
    void mapPhotosRequested(const QStringList &assetIds, const QString &title, const QString &bbox);

protected:
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void requestDetails();
    void showDetails(const ImmichAssetDetails &details);
    void showAlbums(const QList<ImmichAlbum> &albums);
    void editLocation();
    MapView *showMap(const ImmichAssetDetails &details, bool editable);
    void clearContent();
    QWidget *addSection(const QString &iconResource, const QString &title,
                        const QList<QWidget *> &lines);
    QLabel *makeLabel(const QString &text, bool muted = false);
    QPushButton *makeLink(const QString &text);
    QString elided(const QString &text, Qt::TextElideMode mode = Qt::ElideRight) const;

    ImmichClient *m_client;
    ThemeManager *m_themeManager;
    QString m_assetId;
    QString m_requestedAssetId;
    QVBoxLayout *m_content;
    QLabel *m_status;
    QWidget *m_albumsBox = nullptr;
    QLabel *m_albumsLabel = nullptr;
    QHash<QString, QList<ImmichAlbum>> m_albumsByAsset;
    QHash<QString, QString> m_albumErrors;
    QHash<QString, QLabel *> m_avatars;
    ImmichAssetDetails m_details;
    MapView *m_map = nullptr; // Kept between photos; only in builds with maps.
    PhotoMarkers *m_mapMarkers = nullptr;
    QPushButton *m_mapEdit = nullptr;
    bool m_mapMarkersStale = true; // Fetch (or take the client's) markers on the next map.
};

} // namespace Aurora
