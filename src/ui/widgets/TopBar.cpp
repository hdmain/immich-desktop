#include "ui/widgets/TopBar.h"

#include "core/Theme.h"
#include "core/AppSettings.h"
#include <QMenu>
#include "core/ThemeManager.h"
#include "ui/IconUtils.h"

#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QWindow>
#include <QtMath>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace Aurora {

TopBar::TopBar(ThemeManager *themeManager, QWidget *parent)
    : QWidget(parent)
    , m_themeManager(themeManager)
    , m_logo(new QLabel(this))
    , m_title(new QLabel(tr("Overview"), this))
    , m_updateButton(new QPushButton(this))
    , m_minimizeButton(new QPushButton(this))
    , m_maximizeButton(new QPushButton(this))
    , m_closeButton(new QPushButton(this))
{
    setObjectName(QStringLiteral("titleBar"));
    setFixedHeight(52);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(16, 0, 6, 0);
    layout->setSpacing(8);

    m_logo->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    layout->addWidget(m_logo);
    refreshLogo();

    auto *separator = new QLabel(QStringLiteral("  /  "), this);
    separator->setProperty("subheading", true);
    layout->addWidget(separator);

    m_title->setProperty("section", true);
    layout->addWidget(m_title);
    layout->addStretch();

    m_profileButton = new QPushButton(this);
    m_profileButton->setObjectName(QStringLiteral("profileMenuButton"));
    m_profileButton->setAccessibleName(tr("Switch profile"));
    m_profileButton->setToolTip(tr("Switch profile"));
    m_profileButton->setMaximumWidth(220);
    auto *profiles = new QMenu(m_profileButton);
    connect(profiles, &QMenu::aboutToShow, this, [this, profiles] {
        profiles->clear();
        for (const auto &profile : AppSettings::profiles()) {
            auto *action = profiles->addAction(profile.name);
            action->setCheckable(true);
            action->setChecked(profile.id == AppSettings::activeProfileId());
            connect(action, &QAction::triggered, this, [id = profile.id] {
                AppSettings::requestProfileSwitch(id);
            });
        }
    });
    m_profileButton->setMenu(profiles);
    refreshProfiles();
    layout->addWidget(m_profileButton);

    m_updateButton->setObjectName(QStringLiteral("updateButton"));
    m_updateButton->setProperty("windowControl", true);
    m_updateButton->setCursor(Qt::PointingHandCursor);
    m_updateButton->setFixedHeight(36);
    m_updateButton->setIconSize(QSize(18, 18));
    m_updateButton->setVisible(false);
    configureActionButton(m_updateButton, QStringLiteral(":/icons/download.svg"));
    layout->addWidget(m_updateButton);

    auto prepareControl = [layout](QPushButton *button, const QString &name) {
        button->setObjectName(name);
        button->setProperty("windowControl", true);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(42, 36);
        button->setIconSize(QSize(18, 18));
        layout->addWidget(button);
    };

    prepareControl(m_minimizeButton, QStringLiteral("minimizeButton"));
    prepareControl(m_maximizeButton, QStringLiteral("maximizeButton"));
    prepareControl(m_closeButton, QStringLiteral("closeButton"));

    connect(m_updateButton, &QPushButton::clicked, this, &TopBar::updatesRequested);
    connect(m_minimizeButton, &QPushButton::clicked, this, [this] { window()->showMinimized(); });
    connect(m_maximizeButton, &QPushButton::clicked, this, &TopBar::toggleMaximized);
    connect(m_closeButton, &QPushButton::clicked, this, [this] { window()->close(); });
    connect(m_themeManager, &ThemeManager::appearanceChanged, this, &TopBar::refreshIcons);
    refreshIcons();
}

void TopBar::refreshProfiles()
{
    const auto profiles = AppSettings::profiles();
    // No switcher when there is only one saved account.
    m_profileButton->setVisible(profiles.size() > 1);
    if (profiles.size() <= 1) {
        window()->setWindowTitle(QStringLiteral("immich"));
        return;
    }
    for (const auto &profile : profiles) {
        if (profile.id == AppSettings::activeProfileId()) {
            m_profileButton->setText(profile.name);
            window()->setWindowTitle(tr("immich - %1").arg(profile.name));
            break;
        }
    }
}

void TopBar::setPageTitle(const QString &title)
{
    m_title->setText(title);
}

void TopBar::setUpdateAvailable(bool available, const QString &version)
{
    m_updateButton->setVisible(available);
    if (available) {
        setActionButtonLabel(m_updateButton, version.isEmpty()
                                    ? tr("  Update available")
                                    : tr("  Update to v%1").arg(version));
        m_updateButton->setToolTip(tr("Open the Updates page"));
    }
    refreshIcons();
}

void TopBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        toggleMaximized();
    QWidget::mouseDoubleClickEvent(event);
}

void TopBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && !window()->isMaximized()) {
        if (auto *handle = window()->windowHandle())
            handle->startSystemMove();
    }
    QWidget::mousePressEvent(event);
}

void TopBar::toggleMaximized()
{
#ifdef Q_OS_WIN
    // Qt only stretches a visible frameless window over the work area instead of
    // maximizing it, so Windows would forget the state on minimize. Ask it directly.
    const HWND handle = reinterpret_cast<HWND>(window()->winId());
    if (IsWindow(handle)) {
        ShowWindow(handle, IsZoomed(handle) ? SW_RESTORE : SW_MAXIMIZE);
        return;
    }
#endif
    if (window()->isMaximized()) {
        window()->showNormal();
    } else {
        window()->showMaximized();
    }
}

void TopBar::refreshLogo()
{
    constexpr int kLogoHeight = 46;
    const qreal dpr = devicePixelRatioF();
    const bool dark = isDarkPalette(m_themeManager->palette());
    const QString path = dark ? QStringLiteral(":/branding/immich-logo-inline-on-dark.png")
                              : QStringLiteral(":/branding/immich-logo-inline-on-light.png");
    QPixmap logoPixmap(path);
    if (logoPixmap.isNull())
        logoPixmap = QPixmap(QStringLiteral(":/branding/immich-logo-inline-light.png"));
    // In a custom theme the grey word mark and outline follow the text color;
    // the blue mountains keep theirs.
    if (m_themeManager->preset() == ThemePreset::Custom && !logoPixmap.isNull()) {
        const QColor text = m_themeManager->palette().text;
        QImage image = logoPixmap.toImage().convertToFormat(QImage::Format_ARGB32);
        for (int y = 0; y < image.height(); ++y) {
            auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                const QRgb pixel = line[x];
                const int spread = qMax(qRed(pixel), qMax(qGreen(pixel), qBlue(pixel))) -
                                   qMin(qRed(pixel), qMin(qGreen(pixel), qBlue(pixel)));
                if (qAlpha(pixel) > 0 && spread < 25)
                    line[x] = qRgba(text.red(), text.green(), text.blue(), qAlpha(pixel));
            }
        }
        logoPixmap = QPixmap::fromImage(image);
    }

    const int logoWidth = logoPixmap.isNull()
        ? qRound(kLogoHeight * 3.5)
        : qMax(1, qRound(kLogoHeight * (qreal(logoPixmap.width()) / qreal(logoPixmap.height()))));
    QPixmap scaled = logoPixmap.scaled(
        QSize(qRound(logoWidth * dpr), qRound(kLogoHeight * dpr)),
        Qt::KeepAspectRatio, Qt::SmoothTransformation);
    scaled.setDevicePixelRatio(dpr);
    m_logo->setPixmap(scaled);
    m_logo->setFixedSize(logoWidth, kLogoHeight);
}

void TopBar::refreshIcons()
{
    refreshLogo();

    const QColor color = m_themeManager->palette().text;
    const qreal scale = devicePixelRatioF();
    m_updateButton->setIcon(QIcon(renderSvgIcon(
        QStringLiteral(":/icons/download.svg"), m_themeManager->palette().accent,
        QSize(18, 18), scale)));
    m_minimizeButton->setIcon(QIcon(renderSvgIcon(
        QStringLiteral(":/icons/minus.svg"), color, QSize(18, 18), scale)));
    m_maximizeButton->setIcon(QIcon(renderSvgIcon(
        window()->isMaximized() ? QStringLiteral(":/icons/copy.svg")
                                : QStringLiteral(":/icons/square.svg"),
        color, QSize(16, 16), scale)));
    m_closeButton->setIcon(QIcon(renderSvgIcon(
        QStringLiteral(":/icons/x.svg"), color, QSize(18, 18), scale)));
}

} // namespace Aurora
