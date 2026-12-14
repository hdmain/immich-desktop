#pragma once

#include "core/AppSettings.h"
#include "core/ImmichTypes.h"

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QThreadPool>

class QFileInfo;
class QFileSystemWatcher;
class QTimer;

namespace Aurora {

class ImmichClient;

enum class FolderSyncUiStatus {
    Disabled,
    Unsaved,
    Saving,
    Saved,
    Error,
};

class FolderSyncService final : public QObject {
    Q_OBJECT

public:
    explicit FolderSyncService(ImmichClient *client, QObject *parent = nullptr);

    FolderSyncSettings settings() const;
    void setSettings(const FolderSyncSettings &settings);

    FolderSyncUiStatus uiStatus() const;
    QString statusMessage() const;
    QString statusIconPath() const;

    // Unsynced folder files for Library preview (with Unsaved/Saving/Error badge).
    QList<ImmichAsset> pendingLibraryAssets() const;

    void scanNow();

signals:
    void settingsChanged(const Aurora::FolderSyncSettings &settings);
    void statusChanged();
    void pendingLibraryAssetsChanged();

private slots:
    void handleUploadProgress(const QString &filePath, qint64 bytesSent, qint64 bytesTotal);
    void handleAssetUploaded(const QString &filePath, const QString &assetId, bool duplicate);
    void handleUploadFailed(const QString &filePath, const QString &message);
    void handleAssetsAddedToAlbum(const QString &albumId, const QStringList &assetIds);
    void handleAddAssetsToAlbumFailed(const QString &albumId, const QStringList &assetIds,
                                      const QString &message);
    void handleOnlineChanged(bool online);
    void handleConfigurationChanged(bool configured);
    void handleActiveEndpointChanged(bool usingLocal, const QString &activeUrl);

private:
    struct PendingFile {
        QString fingerprint;
        qint64 stableSinceMs = 0;
    };
    struct ScanResult {
        QSet<QString> directories;
        QString missingRoot;
        QList<ImmichAsset> assets;
        QHash<QString, QString> fingerprints;
    };

    static bool isMediaFile(const QFileInfo &info);
    static bool isVideoFile(const QString &path);
    static QString fingerprint(const QFileInfo &info);
    static QString localAssetId(const QString &path);
    static ImmichAsset assetFromLocalFile(const QFileInfo &info);
    bool isUnderSyncFolder(const QString &path) const;
    QString albumIdForPath(const QString &path) const;
    bool canUploadNow() const;
    void markSynced(const QString &path);
    void markError(const QString &path, const QString &message);
    void loadSyncedState();
    void saveSyncedState();
    void resetScanning();
    void updateWatcher(const QSet<QString> &directories);
    static ScanResult scanFolders(const QStringList &roots, const QHash<QString, QString> &synced);
    void applyScan(ScanResult result, qint64 startedAt);
    void refreshStatus();
    void setStatus(FolderSyncUiStatus status, const QString &message);
    void publishLibraryPending();

    ImmichClient *m_client = nullptr;
    QString m_stateFilePath;
    AppSettings m_store;
    FolderSyncSettings m_settings;
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer *m_scanTimer = nullptr;
    QTimer *m_stabilityTimer = nullptr;
    QTimer *m_changeTimer = nullptr;
    QThreadPool m_worker;
    QElapsedTimer m_scanClock;
    quint64 m_scanGeneration = 0;
    bool m_scanning = false;
    bool m_scanAgain = false;
    QString m_missingRoot;
    QList<ImmichAsset> m_folderAssets;
    QHash<QString, PendingFile> m_pending;
    QSet<QString> m_queued;
    // Uploaded assets waiting to be attached to a sync-folder album.
    QHash<QString, QString> m_pendingAlbumByAssetId;
    QHash<QString, QString> m_syncedFingerprints;
    int m_syncedCount = 0;
    QHash<QString, QString> m_errors;
    QList<ImmichAsset> m_libraryPending;
    FolderSyncUiStatus m_uiStatus = FolderSyncUiStatus::Disabled;
    QString m_statusMessage;
    QString m_lastUploadName;
};

} // namespace Aurora
