#include "core/AppSettings.h"
#include "core/FolderSyncService.h"

#include "core/ImmichClient.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>
#include <QSaveFile>
#include <QTimer>

#include <algorithm>
#include <iterator>
#include <utility>

namespace Aurora {
namespace {

constexpr qint64 kStabilityMs = 1500;
constexpr int kScanIntervalMs = 8000;

} // namespace

FolderSyncService::FolderSyncService(ImmichClient *client, QObject *parent)
    : QObject(parent)
    , m_client(client)
    , m_stateFilePath(AppSettings::profileDataDirectory() + QStringLiteral("/folder-sync-state.json"))
    , m_settings(m_store.loadFolderSync())
    , m_watcher(new QFileSystemWatcher(this))
    , m_scanTimer(new QTimer(this))
    , m_stabilityTimer(new QTimer(this))
    , m_changeTimer(new QTimer(this))
{
    m_worker.setMaxThreadCount(1);
    m_scanClock.start();
    m_scanTimer->setInterval(kScanIntervalMs);
    connect(m_scanTimer, &QTimer::timeout, this, &FolderSyncService::scanNow);
    m_stabilityTimer->setSingleShot(true);
    m_stabilityTimer->setTimerType(Qt::PreciseTimer);
    connect(m_stabilityTimer, &QTimer::timeout, this, &FolderSyncService::scanNow);

    // A copy can generate many directory notifications. Keep one pending scan.
    m_changeTimer->setSingleShot(true);
    m_changeTimer->setInterval(300);
    connect(m_changeTimer, &QTimer::timeout, this, &FolderSyncService::scanNow);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this,
            [this] { m_changeTimer->start(); });

    connect(m_client, &ImmichClient::uploadProgress, this,
            &FolderSyncService::handleUploadProgress);
    connect(m_client, &ImmichClient::assetUploaded, this,
            &FolderSyncService::handleAssetUploaded);
    connect(m_client, &ImmichClient::assetUploadFailed, this,
            &FolderSyncService::handleUploadFailed);
    connect(m_client, &ImmichClient::assetsAddedToAlbum, this,
            &FolderSyncService::handleAssetsAddedToAlbum);
    connect(m_client, &ImmichClient::addAssetsToAlbumFailed, this,
            &FolderSyncService::handleAddAssetsToAlbumFailed);
    connect(m_client, &ImmichClient::onlineChanged, this,
            &FolderSyncService::handleOnlineChanged);
    connect(m_client, &ImmichClient::configurationChanged, this,
            &FolderSyncService::handleConfigurationChanged);
    connect(m_client, &ImmichClient::activeEndpointChanged, this,
            &FolderSyncService::handleActiveEndpointChanged);
    connect(m_client, &ImmichClient::uploadQueueChanged, this, &FolderSyncService::refreshStatus);

    loadSyncedState();
    resetScanning();
}

FolderSyncSettings FolderSyncService::settings() const
{
    return m_settings;
}

void FolderSyncService::setSettings(const FolderSyncSettings &settings)
{
    FolderSyncSettings normalized = settings;
    normalized.folders.clear();
    for (const FolderSyncFolder &folder : settings.folders) {
        if (folder.path.trimmed().isEmpty())
            continue;
        const QFileInfo info(QDir::cleanPath(folder.path.trimmed()));
        const QString path =
            info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
        bool duplicate = false;
        for (const FolderSyncFolder &existing : normalized.folders) {
#ifdef Q_OS_WIN
            if (existing.path.compare(path, Qt::CaseInsensitive) == 0) {
#else
            if (existing.path == path) {
#endif
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            normalized.folders.append({path, folder.albumId.trimmed()});
    }

    const bool changed = normalized.enabled != m_settings.enabled ||
                         normalized.localNetworkOnly != m_settings.localNetworkOnly ||
                         normalized.folders != m_settings.folders;
    m_settings = normalized;
    m_store.saveFolderSync(m_settings);
    if (changed) {
        for (auto it = m_queued.begin(); it != m_queued.end();)
            it = isUnderSyncFolder(*it) ? std::next(it) : m_queued.erase(it);
        for (auto it = m_errors.begin(); it != m_errors.end();)
            it = isUnderSyncFolder(it.key()) ? std::next(it) : m_errors.erase(it);
        for (auto it = m_pendingAlbumByAssetId.begin(); it != m_pendingAlbumByAssetId.end();) {
            if (isUnderSyncFolder(it.value()))
                ++it;
            else
                it = m_pendingAlbumByAssetId.erase(it);
        }
        resetScanning();
        emit settingsChanged(m_settings);
    }
}

FolderSyncUiStatus FolderSyncService::uiStatus() const
{
    return m_uiStatus;
}

QString FolderSyncService::statusMessage() const
{
    return m_statusMessage;
}

QString FolderSyncService::statusIconPath() const
{
    switch (m_uiStatus) {
    case FolderSyncUiStatus::Saved:
        return QStringLiteral(":/icons/cloud-check.svg");
    case FolderSyncUiStatus::Saving:
        return QStringLiteral(":/icons/cloud-upload.svg");
    case FolderSyncUiStatus::Error:
        return QStringLiteral(":/icons/cloud-alert.svg");
    case FolderSyncUiStatus::Unsaved:
        return QStringLiteral(":/icons/cloud-off.svg");
    case FolderSyncUiStatus::Disabled:
    default:
        return QStringLiteral(":/icons/folder-sync.svg");
    }
}

QList<ImmichAsset> FolderSyncService::pendingLibraryAssets() const
{
    return m_libraryPending;
}

void FolderSyncService::resetScanning()
{
    ++m_scanGeneration;
    m_scanAgain = false;
    m_changeTimer->stop();
    m_stabilityTimer->stop();
    m_scanTimer->stop();
    m_pending.clear();
    m_missingRoot.clear();
    m_syncedCount = 0;
    if (m_settings.enabled) {
        for (auto it = m_syncedFingerprints.cbegin(); it != m_syncedFingerprints.cend(); ++it)
            if (isUnderSyncFolder(it.key()))
                ++m_syncedCount;
    }
    updateWatcher({});
    m_folderAssets.clear();
    publishLibraryPending();
    refreshStatus();
    if (m_settings.enabled && !m_settings.folders.isEmpty()) {
        m_scanTimer->start();
        scanNow();
    }
}

void FolderSyncService::scanNow()
{
    if (!m_settings.enabled || m_settings.folders.isEmpty())
        return;
    if (m_scanning) {
        m_scanAgain = true;
        return;
    }

    m_scanning = true;
    // No widget, watcher or mutable service state is accessed by the worker.
    // The owned pool joins before QObject teardown, and queued calls are scoped to this service.
    m_worker.start([this, generation = m_scanGeneration, startedAt = m_scanClock.elapsed(),
                    roots = m_settings.folderPaths(),
                    synced = m_syncedFingerprints] {
        auto result = scanFolders(roots, synced);
        QMetaObject::invokeMethod(this, [this, generation, startedAt, result = std::move(result)]() mutable {
            if (generation == m_scanGeneration)
                applyScan(std::move(result), startedAt);
            m_scanning = false;
            if (std::exchange(m_scanAgain, false))
                scanNow();
        }, Qt::QueuedConnection);
    });
}

void FolderSyncService::applyScan(ScanResult result, qint64 startedAt)
{
    updateWatcher(result.directories);
    m_missingRoot = result.missingRoot;
    m_stabilityTimer->stop();
    const qint64 now = m_scanClock.elapsed();
    const bool upload = canUploadNow();
    QHash<QString, PendingFile> pending;
    QStringList ready;
    qint64 delay = kStabilityMs;
    // An upload may have completed while the snapshot was being built.
    result.assets.removeIf([this, &result](const ImmichAsset &asset) {
        return m_syncedFingerprints.contains(asset.localPath) &&
               m_syncedFingerprints.value(asset.localPath) == result.fingerprints.value(asset.localPath);
    });
    m_folderAssets = std::move(result.assets);
    for (const auto &asset : std::as_const(m_folderAssets)) {
        const QString &path = asset.localPath;
        if (!upload || asset.fileSize <= 0 || m_queued.contains(path))
            continue;
        const QString current = result.fingerprints.value(path);
        PendingFile file = m_pending.value(path);
        if (file.fingerprint != current) {
            file = {current, now};
            m_errors.remove(path);
        }
        // A slow scan may have visited this file long before the results
        // arrived. Only count the time between two distinct observations.
        const qint64 readyAt = file.stableSinceMs + kStabilityMs;
        if (startedAt < readyAt) {
            delay = qMin(delay, qMax<qint64>(0, readyAt - now));
            pending.insert(path, file);
        } else {
            ready.append(path);
            m_queued.insert(path);
            m_errors.remove(path);
        }
    }
    m_pending = std::move(pending);
    if (!m_pending.isEmpty())
        m_stabilityTimer->start(int(delay));
    if (!ready.isEmpty())
        m_client->uploadAssets(ready);
    refreshStatus();
    publishLibraryPending();
}

void FolderSyncService::handleUploadProgress(const QString &filePath, qint64, qint64)
{
    if (!isUnderSyncFolder(filePath))
        return;
    const QString name = QFileInfo(filePath).fileName();
    if (m_lastUploadName != name) {
        m_lastUploadName = name;
        refreshStatus();
    }
}

void FolderSyncService::handleAssetUploaded(const QString &filePath, const QString &assetId,
                                            bool)
{
    if (!isUnderSyncFolder(filePath))
        return;
    m_pending.remove(filePath);
    m_errors.remove(filePath);
    m_lastUploadName = QFileInfo(filePath).fileName();
    const QString albumId = albumIdForPath(filePath);
    if (albumId.isEmpty() || assetId.isEmpty()) {
        m_queued.remove(filePath);
        markSynced(filePath);
        refreshStatus();
        publishLibraryPending();
        return;
    }
    m_queued.insert(filePath);
    m_pendingAlbumByAssetId.insert(assetId, QFileInfo(filePath).absoluteFilePath());
    m_client->addAssetsToAlbum(albumId, {assetId});
    refreshStatus();
    publishLibraryPending();
}

void FolderSyncService::handleUploadFailed(const QString &filePath, const QString &message)
{
    if (!isUnderSyncFolder(filePath))
        return;
    m_queued.remove(filePath);
    markError(filePath, message);
    refreshStatus();
    publishLibraryPending();
}

void FolderSyncService::handleAssetsAddedToAlbum(const QString &, const QStringList &assetIds)
{
    bool touched = false;
    for (const QString &assetId : assetIds) {
        if (!m_pendingAlbumByAssetId.contains(assetId))
            continue;
        const QString filePath = m_pendingAlbumByAssetId.take(assetId);
        m_queued.remove(filePath);
        m_errors.remove(filePath);
        markSynced(filePath);
        touched = true;
    }
    if (!touched)
        return;
    refreshStatus();
    publishLibraryPending();
}

void FolderSyncService::handleAddAssetsToAlbumFailed(const QString &, const QStringList &assetIds,
                                                    const QString &message)
{
    bool touched = false;
    for (const QString &assetId : assetIds) {
        if (!m_pendingAlbumByAssetId.contains(assetId))
            continue;
        const QString filePath = m_pendingAlbumByAssetId.take(assetId);
        m_queued.remove(filePath);
        markError(filePath, message);
        touched = true;
    }
    if (!touched)
        return;
    refreshStatus();
    publishLibraryPending();
}

void FolderSyncService::handleOnlineChanged(bool)
{
    refreshStatus();
    if (canUploadNow())
        scanNow();
    else
        publishLibraryPending();
}

void FolderSyncService::handleConfigurationChanged(bool)
{
    refreshStatus();
    if (canUploadNow())
        scanNow();
    else
        publishLibraryPending();
}

void FolderSyncService::handleActiveEndpointChanged(bool, const QString &)
{
    refreshStatus();
    if (canUploadNow())
        scanNow();
    else
        publishLibraryPending();
}

bool FolderSyncService::isMediaFile(const QFileInfo &info)
{
    static const QSet<QString> extensions = {
        QStringLiteral("jpg"),  QStringLiteral("jpeg"), QStringLiteral("png"),
        QStringLiteral("gif"),  QStringLiteral("webp"), QStringLiteral("heic"),
        QStringLiteral("heif"), QStringLiteral("tif"),  QStringLiteral("tiff"),
        QStringLiteral("bmp"),  QStringLiteral("raw"),  QStringLiteral("dng"),
        QStringLiteral("cr2"),  QStringLiteral("nef"),  QStringLiteral("arw"),
        QStringLiteral("mp4"),  QStringLiteral("mov"),  QStringLiteral("m4v"),
        QStringLiteral("avi"),  QStringLiteral("mkv"),  QStringLiteral("webm"),
        QStringLiteral("3gp"),
    };
    if (!info.isFile())
        return false;
    if (info.fileName().startsWith(u'.'))
        return false;
    return extensions.contains(info.suffix().toLower());
}

bool FolderSyncService::isVideoFile(const QString &path)
{
    static const QSet<QString> extensions = {
        QStringLiteral("mp4"), QStringLiteral("mov"), QStringLiteral("m4v"),
        QStringLiteral("avi"), QStringLiteral("mkv"), QStringLiteral("webm"),
        QStringLiteral("3gp"),
    };
    return extensions.contains(QFileInfo(path).suffix().toLower());
}

QString FolderSyncService::fingerprint(const QFileInfo &info)
{
    return QStringLiteral("%1:%2")
        .arg(info.size())
        .arg(info.lastModified().toMSecsSinceEpoch());
}

QString FolderSyncService::localAssetId(const QString &path)
{
    const QByteArray hash =
        QCryptographicHash::hash(QFileInfo(path).absoluteFilePath().toUtf8(),
                                 QCryptographicHash::Sha1)
            .toHex();
    return QStringLiteral("local:") + QString::fromLatin1(hash);
}

ImmichAsset FolderSyncService::assetFromLocalFile(const QFileInfo &info)
{
    ImmichAsset asset;
    const QString path = info.absoluteFilePath();
    asset.id = localAssetId(path);
    asset.localPath = info.absoluteFilePath();
    asset.fileName = info.fileName();
    asset.fileSize = info.size();
    asset.modifiedAt = info.lastModified();
    asset.type = isVideoFile(path) ? QStringLiteral("VIDEO") : QStringLiteral("IMAGE");
    asset.takenAt = info.birthTime().isValid() ? info.birthTime() : info.lastModified();
    asset.localSyncState = LocalSyncState::Unsaved;

    QImageReader reader(path);
    const QSize size = reader.size();
    if (size.isValid() && size.height() > 0)
        asset.aspectRatio = qBound(0.2, qreal(size.width()) / qreal(size.height()), 8.0);
    return asset;
}

bool FolderSyncService::isUnderSyncFolder(const QString &path) const
{
    const QString absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    for (const FolderSyncFolder &folder : m_settings.folders) {
        QString prefix = QDir::fromNativeSeparators(QFileInfo(folder.path).absoluteFilePath());
        if (!prefix.endsWith(u'/'))
            prefix += u'/';
#ifdef Q_OS_WIN
        if (absolute.startsWith(prefix, Qt::CaseInsensitive))
#else
        if (absolute.startsWith(prefix))
#endif
            return true;
    }
    return false;
}

QString FolderSyncService::albumIdForPath(const QString &path) const
{
    const QString absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    QString bestAlbum;
    int bestLength = -1;
    for (const FolderSyncFolder &folder : m_settings.folders) {
        QString prefix = QDir::fromNativeSeparators(QFileInfo(folder.path).absoluteFilePath());
        if (!prefix.endsWith(u'/'))
            prefix += u'/';
#ifdef Q_OS_WIN
        const bool match = absolute.startsWith(prefix, Qt::CaseInsensitive);
#else
        const bool match = absolute.startsWith(prefix);
#endif
        if (!match)
            continue;
        if (prefix.size() > bestLength) {
            bestLength = prefix.size();
            bestAlbum = folder.albumId;
        }
    }
    return bestAlbum;
}

bool FolderSyncService::canUploadNow() const
{
    if (!m_settings.enabled || !m_client->isConfigured() || !m_client->isOnline())
        return false;
    if (m_settings.localNetworkOnly && !m_client->usingLocalEndpoint())
        return false;
    return true;
}

void FolderSyncService::markSynced(const QString &path)
{
    const QString key = QFileInfo(path).absoluteFilePath();
    if (!m_syncedFingerprints.contains(key))
        ++m_syncedCount;
    m_syncedFingerprints.insert(key, fingerprint(QFileInfo(path)));
    m_folderAssets.removeIf([&key](const ImmichAsset &asset) { return asset.localPath == key; });
    saveSyncedState();
}

void FolderSyncService::markError(const QString &path, const QString &message)
{
    m_errors.insert(QFileInfo(path).absoluteFilePath(), message);
}

void FolderSyncService::loadSyncedState()
{
    m_syncedFingerprints.clear();
    QFile file(m_stateFilePath);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    // Fingerprints are keyed by absolute file path. Keep them when adding,
    // removing, or reordering roots, including the legacy single-folder state.
    const QJsonObject files = root.value(QStringLiteral("files")).toObject();
    for (auto it = files.begin(); it != files.end(); ++it)
        m_syncedFingerprints.insert(it.key(), it.value().toString());
}

void FolderSyncService::saveSyncedState()
{
    m_worker.start([path = m_stateFilePath, folders = m_settings.folderPaths(),
                    synced = m_syncedFingerprints] {
        QJsonObject files;
        for (auto it = synced.cbegin(); it != synced.cend(); ++it)
            files.insert(it.key(), it.value());
        QJsonObject root;
        root.insert(QStringLiteral("folders"), QJsonArray::fromStringList(folders));
        root.insert(QStringLiteral("files"), files);

        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            return;
        file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        file.commit();
    });
}

void FolderSyncService::updateWatcher(const QSet<QString> &directories)
{
    const QStringList paths = m_watcher->directories();
    const QSet<QString> watched(paths.cbegin(), paths.cend());
    const auto removed = watched - directories;
    const auto added = directories - watched;
    if (!removed.isEmpty())
        m_watcher->removePaths(removed.values());
    if (!added.isEmpty())
        m_watcher->addPaths(added.values());
}

void FolderSyncService::refreshStatus()
{
    if (!m_settings.enabled) {
        setStatus(FolderSyncUiStatus::Disabled,
                  tr("Folder sync is turned off."));
        return;
    }
    if (m_settings.folders.isEmpty()) {
        setStatus(FolderSyncUiStatus::Unsaved,
                  tr("Choose a folder to watch for photos and videos."));
        return;
    }
    if (!m_missingRoot.isEmpty()) {
        setStatus(FolderSyncUiStatus::Error,
                  tr("Sync folder does not exist: %1").arg(m_missingRoot));
        return;
    }
    if (!m_client->isConfigured()) {
        setStatus(FolderSyncUiStatus::Unsaved,
                  tr("Connect to Immich in Settings → Immich Server first."));
        return;
    }
    if (m_settings.localNetworkOnly && !m_client->usingLocalEndpoint()) {
        setStatus(FolderSyncUiStatus::Unsaved,
                  tr("Waiting for Immich on the local network. "
                     "Files already show in Library with an unsaved badge."));
        return;
    }
    if (!m_queued.isEmpty() || !m_pendingAlbumByAssetId.isEmpty()) {
        setStatus(FolderSyncUiStatus::Saving,
                  m_lastUploadName.isEmpty()
                      ? tr("Saving to Immich…")
                      : tr("Saving %1…").arg(m_lastUploadName));
        return;
    }
    if (!m_pending.isEmpty()) {
        setStatus(FolderSyncUiStatus::Unsaved,
                  tr("Waiting for %n file(s) to finish copying…", nullptr,
                     m_pending.size()));
        return;
    }
    if (!m_errors.isEmpty()) {
        setStatus(FolderSyncUiStatus::Error,
                  tr("Could not sync %1: %2")
                      .arg(QFileInfo(m_errors.cbegin().key()).fileName(),
                           m_errors.cbegin().value()));
        return;
    }
    if (!m_client->isOnline()) {
        setStatus(FolderSyncUiStatus::Unsaved,
                  tr("Offline - new files will upload when Immich is reachable."));
        return;
    }

    setStatus(FolderSyncUiStatus::Saved,
              tr("Up to date with Immich (%n synced file(s)).", nullptr,
                 m_syncedCount));
}

void FolderSyncService::setStatus(FolderSyncUiStatus status, const QString &message)
{
    if (m_uiStatus == status && m_statusMessage == message)
        return;
    m_uiStatus = status;
    m_statusMessage = message;
    emit statusChanged();
}

void FolderSyncService::publishLibraryPending()
{
    QList<ImmichAsset> pending = m_folderAssets;
    for (auto &asset : pending) {
        // Album assignments stay in m_queued until that operation also finishes.
        if (m_queued.contains(asset.localPath))
            asset.localSyncState = LocalSyncState::Saving;
        else if (m_errors.contains(asset.localPath))
            asset.localSyncState = LocalSyncState::Error;
    }

    if (pending.size() == m_libraryPending.size()) {
        bool same = true;
        for (int i = 0; i < pending.size(); ++i) {
            const ImmichAsset &a = pending.at(i);
            const ImmichAsset &b = m_libraryPending.at(i);
            if (a.id != b.id || a.localSyncState != b.localSyncState ||
                a.localPath != b.localPath || a.fileSize != b.fileSize ||
                a.modifiedAt != b.modifiedAt) {
                same = false;
                break;
            }
        }
        if (same)
            return;
    }

    m_libraryPending = pending;
    emit pendingLibraryAssetsChanged();
}

FolderSyncService::ScanResult FolderSyncService::scanFolders(
    const QStringList &roots, const QHash<QString, QString> &synced)
{
    ScanResult result;
    QSet<QString> seen;
    for (const QString &root : roots) {
        if (!QDir(root).exists()) {
            if (result.missingRoot.isEmpty())
                result.missingRoot = root;
            continue;
        }
        result.directories.insert(root);
        QDirIterator it(root, QDir::Dirs | QDir::Files | QDir::Readable | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            const auto info = it.fileInfo();
            const QString path = info.absoluteFilePath();
            if (info.isDir()) {
                result.directories.insert(path);
                continue;
            }
#ifdef Q_OS_WIN
            const QString key = path.toCaseFolded();
#else
            const QString &key = path;
#endif
            if (seen.contains(key) || !isMediaFile(info))
                continue;
            seen.insert(key);
            const QString current = fingerprint(info);
            if (synced.value(path) == current)
                continue;
            result.fingerprints.insert(path, current);
            result.assets.append(assetFromLocalFile(info));
        }
    }
    std::sort(result.assets.begin(), result.assets.end(),
              [](const ImmichAsset &a, const ImmichAsset &b) { return a.takenAt > b.takenAt; });
    return result;
}

} // namespace Aurora
