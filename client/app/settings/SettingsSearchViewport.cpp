#include "settings/SettingsSearchViewport.h"

#include <QPointer>
#include <QQuickItem>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <utility>

SettingsSearchViewport::SettingsSearchViewport(QObject* parent)
    : QObject(parent) {}

bool SettingsSearchViewport::reveal(QQuickItem* target,
                                    QQuickItem* viewport,
                                    QQuickItem* focusItem,
                                    QQuickItem* caption) {
    if (!target || !viewport)
        return false;

    const QPointer<QQuickItem> guardedTarget = target;
    const QPointer<QQuickItem> guardedViewport = viewport;
    const QPointer<QQuickItem> guardedFocus = focusItem;
    const QPointer<QQuickItem> guardedCaption = caption;
    const QPointer<QQuickItem> content = qvariant_cast<QQuickItem*>(viewport->property("contentItem"));
    if (!content || !content->isAncestorOf(target) || (caption && !content->isAncestorOf(caption)))
        return false;

    // Layouts request polish on their ancestors, so settle the outside first.
    QList<QPointer<QQuickItem>> ancestors;
    for (auto* item = target; item; item = item->parentItem()) ancestors.prepend(item);
    for (const auto& item : std::as_const(ancestors))
        if (item)
            item->ensurePolished();

    if (!guardedTarget || !guardedViewport || !content || !content->isAncestorOf(guardedTarget))
        return false;

    // A newly shown StackLayout page also resizes sibling rows above the target.
    // Settle widths down the existing page subtree, then propagate heights back up.
    QList<QPointer<QQuickItem>> pageItems;
    const auto appendSubtree = [&pageItems](auto&& self, QQuickItem* item) -> void {
        pageItems.append(item);
        for (auto* child : item->childItems()) self(self, child);
    };
    appendSubtree(appendSubtree, content);
    for (const auto& item : std::as_const(pageItems))
        if (item)
            item->ensurePolished();
    for (auto item = pageItems.crbegin(); item != pageItems.crend(); ++item)
        if (*item)
            (*item)->ensurePolished();
    for (auto item = ancestors.crbegin(); item != ancestors.crend(); ++item)
        if (*item)
            (*item)->ensurePolished();
    for (const auto& item : std::as_const(ancestors))
        if (item)
            item->ensurePolished();

    if (!guardedTarget || !guardedViewport || !content || !content->isAncestorOf(guardedTarget))
        return false;

    const qreal height = viewport->height();
    const qreal contentHeight = viewport->property("contentHeight").toReal();
    const qreal currentY = viewport->property("contentY").toReal();
    const qreal originY = viewport->property("originY").toReal();
    if (!target->isVisible() || target->width() <= 0 || target->height() <= 0 || height <= 0 ||
        !std::isfinite(contentHeight) || contentHeight <= 0 || !std::isfinite(currentY))
        return false;

    QRectF bounds = target->mapRectToItem(content, target->boundingRect());
    if (caption) {
        if (!guardedCaption || !content->isAncestorOf(guardedCaption) || !guardedCaption->isVisible() ||
            guardedCaption->width() <= 0 || guardedCaption->height() <= 0)
            return false;
        bounds = bounds.united(guardedCaption->mapRectToItem(content, guardedCaption->boundingRect()));
    }
    if (!std::isfinite(bounds.top()) || !std::isfinite(bounds.bottom()))
        return false;

    qreal nextY = currentY;
    if (bounds.height() >= height || bounds.top() < currentY)
        nextY = bounds.top();
    else if (bounds.bottom() > currentY + height)
        nextY = bounds.bottom() - height;
    nextY = std::clamp(nextY, originY, std::max(originY, originY + contentHeight - height));
    if (!viewport->setProperty("contentY", nextY))
        return false;

    if (guardedFocus && guardedFocus->isEnabled() && guardedFocus->isVisible())
        guardedFocus->forceActiveFocus(Qt::OtherFocusReason);
    return true;
}
