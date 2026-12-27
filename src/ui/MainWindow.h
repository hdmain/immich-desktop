#pragma once

#include <QList>
#include <QMainWindow>
#include <QString>

class QCloseEvent;
class QEvent;
class QHideEvent;
class QResizeEvent;
class QShowEvent;
class QSystemTrayIcon;

namespace Aurora {

class AnimatedStackedWidget;
class FolderSyncService;
class ImmichClient;
class ResizeHandle;
class SettingsPage;
class Sidebar;
class ThemeManager;
class TopBar;
class UpdateManager;

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(ThemeManager *themeManager, UpdateManager *updateManager,
                        ImmichClient *immichClient, FolderSyncService *folderSync,
                        QWidget *parent = nullptr);

    // Position, size and maximized state, for handing over to a new window.
    QByteArray savePlacement() const;
    void restorePlacement(const QByteArray &data);
    void raiseToFront();
    void scheduleStartupUpdateCheck();
    void scheduleGitHubStarPrompt();
    void showAppearanceSettings();
    int currentPage() const { return m_pageIndex; }

signals:
    void languageChangeRequested(const QString &language);

protected:
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void setupTrayIcon();
    void quitApplication();
    bool closeToTrayEnabled() const;
    void releaseIdleMemory();

    void applyWindowCorners();
    void ensureResizableFrame();
    void selectPage(int index);
    void updateResizeHandles();
    void notifyUpdateAvailable();
    void maybeShowGitHubStarPrompt();
    void promptClientCertPassword();
    void refreshTrayIcon();

    TopBar *m_topBar;
    AnimatedStackedWidget *m_pages;
    SettingsPage *m_settingsPage;
    Sidebar *m_sidebar;
    ThemeManager *m_themeManager;
    UpdateManager *m_updateManager;
    ImmichClient *m_immichClient = nullptr;
    QSystemTrayIcon *m_trayIcon = nullptr;
    QList<ResizeHandle *> m_resizeHandles;
    QString m_notifiedUpdateVersion;
    bool m_autoCheckScheduled = false;
    bool m_starPromptScheduled = false;
    bool m_forceQuit = false;
    bool m_sslPasswordPromptOpen = false;
    int m_sslPasswordAttempts = 0;
    int m_pageIndex = 0;
    int m_lastMainPage = 0; // Library, Explore or Map, where Settings' Back returns to.
};

} // namespace Aurora
