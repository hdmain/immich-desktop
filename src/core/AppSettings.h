#pragma once

#include "core/CustomHeaders.h"
#include "core/ImmichTypes.h"
#include "core/Theme.h"
#include "core/TlsConfig.h"

#include <QDateTime>
#include <QPointF>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <memory>
#include <optional>

namespace Aurora {

struct AppearanceSettings {
    ThemePreset preset = ThemePreset::Dark;
    ThemePalette customPalette = ThemePalette::customDefault();
    QString iconPack = QStringLiteral("lucide");
    bool minimalistUi = false;
    bool themedMaps = true; // Recolour maps from the palette instead of Immich's colours.
};

struct UpdateSettings {
    bool autoCheck = true;
    QString skippedVersion;
    QDateTime lastCheckUtc;
};

struct ImmichConnectionSettings {
    QString serverUrl;
    QString localServerUrl;
    QString apiKey;
    CustomHeaders::HeaderList customHeaders;

    TlsCertFormat certFormat = TlsCertFormat::Pkcs12;
    QString clientCertPath;
    QString clientKeyPath;
    QString caCertPath;
    QString keyPassword;
    bool rememberKeyPassword = false;

    bool isConfigured() const
    {
        return !serverUrl.trimmed().isEmpty() && !apiKey.trimmed().isEmpty();
    }

    bool hasLocalServerUrl() const { return !localServerUrl.trimmed().isEmpty(); }

    bool hasClientCert() const { return !clientCertPath.trimmed().isEmpty(); }
};

struct WindowSettings {
    bool closeToTray = true;
    bool autoStart = false;
    bool sidebarCollapsed = false;
    bool viewerInfoOpen = false;
};

struct PlaybackSettings {
    bool hoverPreviewEnabled = true;
    bool copyOriginal = true; // Copy the full-size original; off copies the viewer's preview.
};

struct TimelineSettings {
    bool compactGrid = false;
    int tileSize = 180;
    bool rememberViewed = true; // Recently viewed list and "Last viewed" sort.
};

struct DownloadSettings {
    QString lastDirectory;
};

struct FolderSyncFolder {
    QString path;
    // Empty = upload to the library only; otherwise Immich album id.
    QString albumId;

    bool operator==(const FolderSyncFolder &other) const = default;
};

struct FolderSyncSettings {
    bool enabled = false;
    bool localNetworkOnly = false;
    QList<FolderSyncFolder> folders;

    QStringList folderPaths() const
    {
        QStringList paths;
        paths.reserve(folders.size());
        for (const FolderSyncFolder &folder : folders)
            paths.append(folder.path);
        return paths;
    }
};

struct SupportSettings {
    bool githubStarDismissed = false;
    int launchCount = 0;
};

class AppSettings final {
public:
    explicit AppSettings(const QString &profileId = {});

    struct Profile { QString id; QString name; };
    static QList<Profile> profiles();
    static QString activeProfileId();
    static QString defaultProfileId();
    static QString createProfile(const QString &name);
    static bool renameProfile(const QString &id, const QString &name);
    static bool deleteProfile(const QString &id);
    static bool setActiveProfile(const QString &id);
    static bool setDefaultProfile(const QString &id);
    static void activateDefaultProfile();
    static QString profileDataDirectory();
    static QString profileCacheDirectory();
    // Switching is completed by main only after the old account's services stop.
    static void requestProfileSwitch(const QString &id);
    static constexpr int ProfileSwitchExitCode = 42;

    QString loadLanguage() const;
    void saveLanguage(const QString &language);

    AppearanceSettings loadAppearance() const;
    void saveAppearance(const AppearanceSettings &appearance);

    UpdateSettings loadUpdate() const;
    void saveUpdate(const UpdateSettings &update);

    ImmichConnectionSettings loadImmichConnection() const;
    void saveImmichConnection(const ImmichConnectionSettings &connection);

    WindowSettings loadWindow() const;
    void saveWindow(const WindowSettings &window);

    PlaybackSettings loadPlayback() const;
    void savePlayback(const PlaybackSettings &playback);

    TimelineSettings loadTimeline() const;
    void saveTimeline(const TimelineSettings &timeline);
    // The sort chosen for one view, e.g. "library", "search" or "album:<id>".
    AssetSort loadSort(const QString &view, const AssetSort &fallback = {}) const;
    void saveSort(const QString &view, const AssetSort &sort);
    void clearSort(const QString &view);

    // Where Immich had a photo before this app first moved it, for "Reset to original".
    // An entry without a location means it wasn't known (bulk edit, or no location).
    bool hasOriginalLocation(const QString &assetId) const;
    std::optional<QPointF> loadOriginalLocation(const QString &assetId) const;
    void saveOriginalLocation(const QString &assetId, const std::optional<QPointF> &location);
    void removeOriginalLocation(const QString &assetId);

    DownloadSettings loadDownload() const;
    void saveDownload(const DownloadSettings &download);

    FolderSyncSettings loadFolderSync() const;
    void saveFolderSync(const FolderSyncSettings &folderSync);

    SupportSettings loadSupport() const;
    void saveSupport(const SupportSettings &support);

private:
    mutable QSettings m_settings;
    std::unique_ptr<QSettings> m_accountSettings;
};

} // namespace Aurora
