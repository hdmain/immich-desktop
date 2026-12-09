#include "ui/IconUtils.h"

#include <QFile>
#include <QApplication>
#include <QCache>
#include <QPainterPath>
#include <QPushButton>
#include <QStyle>
#include <QPainter>
#include <QSvgRenderer>

namespace Aurora {
namespace {
QString activeIconPack = QStringLiteral("lucide");
bool minimalistUi = false;
// paintEvent paths (MediaTile) used to re-read/rasterize SVGs every frame while scrolling.
QCache<QString, QPixmap> svgIconCache(256);

void refreshActionButton(QPushButton *button)
{
    const QString label = button->property("actionLabel").toString();
    button->setText(minimalistUi ? QString() : label);
    button->setProperty("iconOnly", minimalistUi || label.isEmpty());
    if (minimalistUi || label.isEmpty()) {
        button->setMinimumWidth(40);
        button->setMaximumWidth(40);
    } else {
        button->setMaximumWidth(button->property("actionMaximumWidth").toInt());
        button->setMinimumWidth(button->property("actionMinimumWidth").toInt());
    }
    if (!label.isEmpty()) {
        button->setToolTip(label);
        button->setAccessibleName(label);
    }
    button->ensurePolished();
    button->style()->unpolish(button);
    button->style()->polish(button);
    const auto color = button->property("primary").toBool() ? QColor(Qt::white)
        : button->palette().color(QPalette::ButtonText);
    button->setIcon(QIcon(renderSvgIcon(button->property("actionIcon").toString(), color,
        QSize(20, 20), button->devicePixelRatioF())));
    button->setIconSize(QSize(20, 20));
    button->updateGeometry();
}
} // namespace

void setIconAppearance(const QString &pack, bool minimalist)
{
    activeIconPack = pack;
    minimalistUi = minimalist;
    svgIconCache.clear();
    for (auto *widget : QApplication::allWidgets()) {
        if (auto *button = qobject_cast<QPushButton *>(widget); button && button->property("actionIcon").isValid())
            refreshActionButton(button);
        widget->update();
    }
}

void configureActionButton(QPushButton *button, const QString &iconResource)
{
    if (!button->property("actionIcon").isValid()) {
        button->setProperty("actionMinimumWidth", button->minimumWidth());
        button->setProperty("actionMaximumWidth", button->maximumWidth());
    }
    button->setProperty("actionLabel", button->text());
    button->setProperty("actionIcon", iconResource);
    refreshActionButton(button);
}

void setActionButtonLabel(QPushButton *button, const QString &label)
{
    button->setProperty("actionLabel", label);
    refreshActionButton(button);
}

QPixmap renderSvgIcon(const QString &resourcePath, const QColor &color,
                      const QSize &size, qreal devicePixelRatio)
{
    const QString cacheKey =
        QStringLiteral("%1|%2|%3|%4x%5|%6")
            .arg(activeIconPack, resourcePath, color.name(QColor::HexArgb))
            .arg(size.width())
            .arg(size.height())
            .arg(devicePixelRatio, 0, 'f', 3);
    if (const QPixmap *cached = svgIconCache.object(cacheKey))
        return *cached;

    QString resolved = resourcePath;
    if (activeIconPack != QStringLiteral("lucide") && resourcePath.startsWith(QStringLiteral(":/icons/"))) {
        const QString alternative = QStringLiteral(":/icons/%1/%2").arg(activeIconPack, resourcePath.mid(8));
        if (QFile::exists(alternative))
            resolved = alternative;
    }
    QFile file(resolved);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    QByteArray source = file.readAll();
    source.replace("currentColor", color.name(QColor::HexRgb).toUtf8());
    QSvgRenderer renderer(source);
    if (!renderer.isValid())
        return {};

    const QSize pixelSize = (size * devicePixelRatio).expandedTo(QSize(1, 1));
    QPixmap pixmap(pixelSize);
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(devicePixelRatio);

    QPainter painter(&pixmap);
    renderer.render(&painter, QRectF(QPointF(0, 0), QSizeF(size)));
    svgIconCache.insert(cacheKey, new QPixmap(pixmap));
    return pixmap;
}

QPixmap circularPixmap(const QPixmap &source, const QSize &size)
{
    if (source.isNull() || !size.isValid() || size.width() <= 0 || size.height() <= 0)
        return {};
    const QPixmap scaled =
        source.scaled(size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    QPixmap circular(size);
    circular.fill(Qt::transparent);
    QPainter painter(&circular);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    QPainterPath path;
    path.addEllipse(QRect(QPoint(0, 0), size));
    painter.setClipPath(path);
    const int x = qMax(0, (scaled.width() - size.width()) / 2);
    const int y = qMax(0, (scaled.height() - size.height()) / 2);
    painter.drawPixmap(0, 0, scaled, x, y, size.width(), size.height());
    return circular;
}

} // namespace Aurora
