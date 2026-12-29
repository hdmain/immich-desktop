#include "ui/widgets/Toast.h"

#include "ui/IconUtils.h"

#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QStyle>
#include <QTimer>

namespace Aurora {

void Toast::showMessage(QWidget *window, const QString &message, const QString &iconResource)
{
    if (!window)
        return;
    Toast *toast = find(window, Kind::Message);
    if (!toast)
        toast = new Toast(window->window(), Kind::Message);
    toast->show(message, iconResource, Style::Error);
}

void Toast::showInfo(QWidget *window, const QString &message)
{
    if (!window)
        return;
    Toast *toast = find(window, Kind::Message);
    if (!toast)
        toast = new Toast(window->window(), Kind::Message);
    toast->show(message, QStringLiteral(":/icons/circle-check.svg"), Style::Info);
}

void Toast::showPending(QWidget *window, const QString &message, const QString &iconResource)
{
    if (!window)
        return;
    Toast *toast = find(window, Kind::Message);
    if (!toast)
        toast = new Toast(window->window(), Kind::Message);
    toast->show(message, iconResource, Style::Progress);
}

void Toast::showProgress(QWidget *window, const QString &message, const QString &actionText,
                         std::function<void()> action, Transfer transfer)
{
    if (!window)
        return;
    Toast *toast = find(window, Kind::Progress, transfer);
    if (!toast) {
        toast = new Toast(window->window(), Kind::Progress);
        toast->m_transfer = transfer;
    }
    toast->m_onAction = std::move(action);
    toast->m_action->setText(actionText);
    toast->m_action->setVisible(!actionText.isEmpty());
    toast->show(message,
                transfer == Transfer::Upload ? QStringLiteral(":/icons/upload.svg")
                                             : QStringLiteral(":/icons/download.svg"),
                Style::Progress);
}

void Toast::setProgressText(QWidget *window, const QString &message, Transfer transfer)
{
    if (Toast *toast = window ? find(window, Kind::Progress, transfer) : nullptr) {
        toast->m_text->setText(message);
        // Widen with a longer text, so a growing percentage doesn't wrap it.
        const int width = toast->m_text->fontMetrics().horizontalAdvance(message) + 2;
        toast->m_text->setMinimumWidth(qMax(toast->m_text->minimumWidth(),
                                            qMin(width, toast->m_text->maximumWidth())));
        toast->adjustSize();
        repositionAll(toast->parentWidget()); // A taller one moves those above it.
    }
}

void Toast::finishProgress(QWidget *window, Transfer transfer)
{
    if (Toast *toast = window ? find(window, Kind::Progress, transfer) : nullptr)
        toast->fadeOut();
}

Toast *Toast::find(QWidget *window, Kind kind, Transfer transfer)
{
    for (Toast *toast : window->window()->findChildren<Toast *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (toast->m_kind == kind && (kind == Kind::Message || toast->m_transfer == transfer))
            return toast;
    }
    return nullptr;
}

void Toast::repositionAll(QWidget *window)
{
    for (Toast *toast : window->findChildren<Toast *>(QString(), Qt::FindDirectChildrenOnly))
        toast->reposition();
}

Toast::Toast(QWidget *window, Kind kind)
    : QFrame(window)
    , m_kind(kind)
    , m_icon(new QLabel(this))
    , m_text(new QLabel(this))
    , m_action(new QPushButton(this))
    , m_timer(new QTimer(this))
{
    setObjectName(QStringLiteral("toast"));
    setAttribute(Qt::WA_StyledBackground, true);
    if (kind == Kind::Message) {
        setCursor(Qt::PointingHandCursor);
        setToolTip(tr("Click to dismiss"));
    }

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(14, 10, 16, 10);
    layout->setSpacing(10);
    m_icon->setFixedSize(18, 18);
    m_text->setWordWrap(true);
    m_text->setMaximumWidth(460);
    m_action->setCursor(Qt::PointingHandCursor);
    m_action->hide();
    layout->addWidget(m_icon, 0, Qt::AlignTop);
    layout->addWidget(m_text, 1);
    layout->addWidget(m_action, 0, Qt::AlignVCenter);
    connect(m_action, &QPushButton::clicked, this, [this] {
        if (m_onAction)
            m_onAction();
    });

    auto *opacity = new QGraphicsOpacityEffect(this);
    setGraphicsEffect(opacity);
    m_fade = new QPropertyAnimation(opacity, "opacity", this);
    m_fade->setDuration(220);
    connect(m_fade, &QPropertyAnimation::finished, this, [this] {
        if (m_fade->endValue().toReal() == 0.0) {
            hide();
            // Toasts above this one can move back down.
            repositionAll(parentWidget());
        }
    });

    m_timer->setSingleShot(true);
    m_timer->setInterval(6000);
    connect(m_timer, &QTimer::timeout, this, &Toast::fadeOut);
    window->installEventFilter(this);
}

void Toast::show(const QString &message, const QString &iconResource, Style style)
{
    static const QHash<Style, QString> styleNames = {{Style::Error, QStringLiteral("error")},
                                                     {Style::Info, QStringLiteral("info")},
                                                     {Style::Progress, QStringLiteral("progress")}};
    setProperty("toastStyle", styleNames.value(style));
    this->style()->unpolish(this);
    this->style()->polish(this);

    m_text->setText(message);
    // Wrap only messages too long for one line (measured with the styled font).
    m_text->ensurePolished();
    m_text->setMinimumWidth(qMin(m_text->fontMetrics().horizontalAdvance(message) + 2,
                                 m_text->maximumWidth()));
    const QColor iconColor = style == Style::Error ? QColor(QStringLiteral("#E5484D"))
                             : style == Style::Info ? QColor(QStringLiteral("#46A758"))
                                                    : palette().color(QPalette::PlaceholderText);
    m_icon->setPixmap(renderSvgIcon(iconResource, iconColor, QSize(18, 18), devicePixelRatioF()));
    adjustSize();
    reposition();
    raise();
    QFrame::show();
    m_fade->stop();
    m_fade->setStartValue(m_fade->targetObject()->property("opacity"));
    m_fade->setEndValue(1.0);
    m_fade->start();
    // Progress and pending messages stay until finished or replaced; others fade.
    if (m_kind == Kind::Message && style != Style::Progress)
        m_timer->start();
    else
        m_timer->stop();
    repositionAll(parentWidget());
}

void Toast::reposition()
{
    const QWidget *window = parentWidget();
    int bottom = window->height() - 32;
    // Progress toasts stack in the order they appeared; a message sits above them.
    for (const Toast *other :
         window->findChildren<Toast *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (other == this && m_kind == Kind::Progress)
            break;
        if (other != this && other->m_kind == Kind::Progress && !other->isHidden())
            bottom -= other->height() + 10;
    }
    move((window->width() - width()) / 2, bottom - height());
}

void Toast::fadeOut()
{
    m_timer->stop();
    m_fade->stop();
    m_fade->setStartValue(m_fade->targetObject()->property("opacity"));
    m_fade->setEndValue(0.0);
    m_fade->start();
}

bool Toast::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        reposition();
    return QFrame::eventFilter(watched, event);
}

void Toast::mousePressEvent(QMouseEvent *)
{
    if (m_kind == Kind::Message)
        fadeOut();
}

} // namespace Aurora
