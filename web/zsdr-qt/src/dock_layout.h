// SPDX-License-Identifier: GPL-3.0-or-later
// Where the panels of the page sit: two panels ("radio", "view") in two dock areas ("left", "right"). An area shows
// its panels stacked or as tabs and can be hidden; a stacked panel can be collapsed to its header. The page keeps
// the layout as a text in the localStorage of the browser (a personal preference, so not in the URL hash); text that
// does not describe a complete layout restores the default. No emscripten here, so it builds natively and has unit
// tests.
#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>

class DockLayout : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("owned by Bridge")
    Q_PROPERTY(QStringList leftPanels READ leftPanels NOTIFY layoutChanged)
    Q_PROPERTY(QStringList rightPanels READ rightPanels NOTIFY layoutChanged)
    Q_PROPERTY(QString leftMode READ leftMode NOTIFY layoutChanged)
    Q_PROPERTY(QString rightMode READ rightMode NOTIFY layoutChanged)
    // The panel a tabbed area shows; always one of its panels, or empty for an empty area.
    Q_PROPERTY(QString leftCurrent READ leftCurrent NOTIFY layoutChanged)
    Q_PROPERTY(QString rightCurrent READ rightCurrent NOTIFY layoutChanged)
    Q_PROPERTY(bool leftHidden READ leftHidden NOTIFY layoutChanged)
    Q_PROPERTY(bool rightHidden READ rightHidden NOTIFY layoutChanged)
    Q_PROPERTY(QStringList collapsed READ collapsed NOTIFY layoutChanged)
    // A panel is being dragged: empty areas show a strip to drop it on. Not part of the layout, not stored.
    Q_PROPERTY(bool dragging READ dragging WRITE setDragging NOTIFY draggingChanged)

public:
    explicit DockLayout(QObject *parent = nullptr);

    QStringList leftPanels() const { return m_left.panels; }
    QStringList rightPanels() const { return m_right.panels; }
    QString leftMode() const { return m_left.mode; }
    QString rightMode() const { return m_right.mode; }
    QString leftCurrent() const { return current(m_left); }
    QString rightCurrent() const { return current(m_right); }
    bool leftHidden() const { return m_left.hidden; }
    bool rightHidden() const { return m_right.hidden; }
    QStringList collapsed() const { return m_collapsed; }
    bool dragging() const { return m_dragging; }
    void setDragging(bool dragging);

    // Puts a panel at an index of an area (the index counts the panels of the area without it; out of range goes to
    // the nearest end). The area shows it: a hidden area comes back and a tabbed one switches to it.
    Q_INVOKABLE void movePanel(const QString &panel, const QString &area, int index);
    Q_INVOKABLE void setMode(const QString &area, const QString &mode);
    Q_INVOKABLE void setCurrent(const QString &area, const QString &panel);
    Q_INVOKABLE void setHidden(const QString &area, bool hidden);
    Q_INVOKABLE void setCollapsed(const QString &panel, bool collapsed);

    // The stored text; restore() takes it back, or the default when the text is not a complete layout.
    QString format() const;
    void restore(const QString &text);

    static const QStringList &panelNames();

signals:
    void layoutChanged();
    void draggingChanged();

private:
    struct Area
    {
        QStringList panels;
        QString mode;
        QString current;   // may name a panel that left; current() checks
        bool hidden = false;
    };

    static QString current(const Area &area);
    static Area defaultRight();
    Area *areaNamed(const QString &name);
    void apply(const QString &before);

    Area m_left;
    Area m_right = defaultRight();
    QStringList m_collapsed;
    bool m_dragging = false;
};
