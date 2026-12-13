// SPDX-License-Identifier: GPL-3.0-or-later
#include "dock_layout.h"

#include <QHash>

#include <algorithm>

namespace {

const QString STACK = QStringLiteral("stack");
const QString TABS = QStringLiteral("tabs");

bool isMode(const QString &mode)
{
    return mode == STACK || mode == TABS;
}

}   // namespace

const QStringList &DockLayout::panelNames()
{
    static const QStringList names{QStringLiteral("radio"), QStringLiteral("view")};
    return names;
}

DockLayout::Area DockLayout::defaultRight()
{
    return Area{panelNames(), STACK, panelNames().first(), false};
}

DockLayout::DockLayout(QObject *parent)
    : QObject(parent)
{
    m_left.mode = STACK;
}

QString DockLayout::current(const Area &area)
{
    if (area.panels.contains(area.current))
        return area.current;
    return area.panels.isEmpty() ? QString() : area.panels.first();
}

DockLayout::Area *DockLayout::areaNamed(const QString &name)
{
    if (name == QLatin1String("left"))
        return &m_left;
    if (name == QLatin1String("right"))
        return &m_right;
    return nullptr;
}

// One signal per call, and only when something changed.
void DockLayout::apply(const QString &before)
{
    if (format() != before)
        emit layoutChanged();
}

void DockLayout::setDragging(bool dragging)
{
    if (dragging == m_dragging)
        return;
    m_dragging = dragging;
    emit draggingChanged();
}

void DockLayout::movePanel(const QString &panel, const QString &area, int index)
{
    Area *target = areaNamed(area);
    if (!target || !panelNames().contains(panel))
        return;
    const QString before = format();
    for (Area *other : {&m_left, &m_right})
        other->panels.removeAll(panel);
    target->panels.insert(std::clamp(index, 0, int(target->panels.size())), panel);
    target->current = panel;
    target->hidden = false;
    apply(before);
}

void DockLayout::setMode(const QString &area, const QString &mode)
{
    Area *target = areaNamed(area);
    if (!target || !isMode(mode))
        return;
    const QString before = format();
    target->mode = mode;
    apply(before);
}

void DockLayout::setCurrent(const QString &area, const QString &panel)
{
    Area *target = areaNamed(area);
    if (!target || !target->panels.contains(panel))
        return;
    const QString before = format();
    target->current = panel;
    apply(before);
}

void DockLayout::setHidden(const QString &area, bool hidden)
{
    Area *target = areaNamed(area);
    if (!target)
        return;
    const QString before = format();
    target->hidden = hidden;
    apply(before);
}

void DockLayout::setCollapsed(const QString &panel, bool collapsed)
{
    if (!panelNames().contains(panel))
        return;
    const QString before = format();
    m_collapsed.removeAll(panel);
    if (collapsed)
        m_collapsed.append(panel);
    apply(before);
}

// The text: left=radio,view&right=&leftMode=tabs&rightMode=stack&leftCurrent=view&rightCurrent=&leftHidden=0
// &rightHidden=0&collapsed=view. current() makes the text of a layout the same whatever order its changes came in.
QString DockLayout::format() const
{
    const auto area = [](const QString &name, const Area &state) {
        return QStringLiteral("%1=%2&%1Mode=%3&%1Current=%4&%1Hidden=%5")
            .arg(name, state.panels.join(','), state.mode, current(state), state.hidden ? "1" : "0");
    };
    QStringList collapsed = m_collapsed;
    collapsed.sort();
    return area("left", m_left) + '&' + area("right", m_right) + QStringLiteral("&collapsed=") + collapsed.join(',');
}

void DockLayout::restore(const QString &text)
{
    QHash<QString, QString> fields;
    for (const QString &pair : text.split('&', Qt::SkipEmptyParts)) {
        const qsizetype equals = pair.indexOf('=');
        if (equals > 0)
            fields.insert(pair.left(equals), pair.mid(equals + 1));
    }
    const QString before = format();
    Area left;
    Area right;
    QStringList collapsed;
    QStringList seen;
    bool valid = true;
    const auto readArea = [&](const QString &name, Area &area) {
        if (!fields.contains(name) || !fields.contains(name + "Mode") || !fields.contains(name + "Hidden"))
            valid = false;
        area.panels = fields.value(name).split(',', Qt::SkipEmptyParts);
        area.mode = fields.value(name + "Mode");
        area.current = fields.value(name + "Current");
        area.hidden = fields.value(name + "Hidden") == QLatin1String("1");
        valid = valid && isMode(area.mode);
        seen += area.panels;
    };
    readArea("left", left);
    readArea("right", right);
    for (const QString &panel : fields.value("collapsed").split(',', Qt::SkipEmptyParts)) {
        valid = valid && panelNames().contains(panel);
        collapsed.append(panel);
    }
    // Every panel exactly once.
    QStringList sorted = seen;
    sorted.sort();
    QStringList expected = panelNames();
    expected.sort();
    valid = valid && sorted == expected;

    if (valid) {
        m_left = left;
        m_right = right;
        m_collapsed = collapsed;
    } else {
        m_left = Area{{}, STACK, QString(), false};
        m_right = defaultRight();
        m_collapsed.clear();
    }
    apply(before);
}
