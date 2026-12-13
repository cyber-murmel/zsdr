// SPDX-License-Identifier: GPL-3.0-or-later
#include "dock_layout.h"

#include <QtTest>

class TstDockLayout : public QObject
{
    Q_OBJECT

private slots:
    void defaultIsBothPanelsStackedOnTheRight();
    void movePanelToTheOtherArea();
    void movePanelWithinAnAreaReorders();
    void indexOutOfRangeGoesToTheNearestEnd();
    void lastPanelOutLeavesAnEmptyArea();
    void movingIntoAHiddenAreaShowsIt();
    void modeCurrentHiddenAndCollapsed();
    void currentFallsBackToAPanelOfTheArea();
    void unknownNamesChangeNothing();
    void noSignalWithoutAChange();
    void draggingIsNotPartOfTheLayout();
    void formatRoundTrips();
    void badTextRestoresTheDefault();
};

namespace {

const QStringList BOTH{"radio", "view"};

}   // namespace

void TstDockLayout::defaultIsBothPanelsStackedOnTheRight()
{
    const DockLayout dock;
    QVERIFY(dock.leftPanels().isEmpty());
    QCOMPARE(dock.rightPanels(), BOTH);
    QCOMPARE(dock.leftMode(), QString("stack"));
    QCOMPARE(dock.rightMode(), QString("stack"));
    QVERIFY(!dock.leftHidden() && !dock.rightHidden());
    QVERIFY(dock.collapsed().isEmpty());
    QCOMPARE(dock.rightCurrent(), QString("radio"));
    QCOMPARE(dock.leftCurrent(), QString());
}

void TstDockLayout::movePanelToTheOtherArea()
{
    DockLayout dock;
    dock.movePanel("radio", "left", 0);
    QCOMPARE(dock.leftPanels(), QStringList{"radio"});
    QCOMPARE(dock.rightPanels(), QStringList{"view"});
    QCOMPARE(dock.leftCurrent(), QString("radio"));
    QCOMPARE(dock.rightCurrent(), QString("view"));
}

void TstDockLayout::movePanelWithinAnAreaReorders()
{
    DockLayout dock;
    dock.movePanel("radio", "right", 1);   // index of the area without the moved panel
    QCOMPARE(dock.rightPanels(), (QStringList{"view", "radio"}));
    dock.movePanel("radio", "right", 0);
    QCOMPARE(dock.rightPanels(), BOTH);
}

void TstDockLayout::indexOutOfRangeGoesToTheNearestEnd()
{
    DockLayout dock;
    dock.movePanel("radio", "left", 99);
    dock.movePanel("view", "left", -5);
    QCOMPARE(dock.leftPanels(), (QStringList{"view", "radio"}));
}

void TstDockLayout::lastPanelOutLeavesAnEmptyArea()
{
    DockLayout dock;
    dock.movePanel("radio", "left", 0);
    dock.movePanel("view", "left", 1);
    QVERIFY(dock.rightPanels().isEmpty());
    QCOMPARE(dock.rightCurrent(), QString());
    QCOMPARE(dock.leftPanels(), BOTH);
}

void TstDockLayout::movingIntoAHiddenAreaShowsIt()
{
    DockLayout dock;
    dock.setHidden("left", true);
    dock.movePanel("radio", "left", 0);
    QVERIFY(!dock.leftHidden());
}

void TstDockLayout::modeCurrentHiddenAndCollapsed()
{
    DockLayout dock;
    dock.setMode("right", "tabs");
    dock.setCurrent("right", "view");
    dock.setHidden("right", true);
    dock.setCollapsed("view", true);
    QCOMPARE(dock.rightMode(), QString("tabs"));
    QCOMPARE(dock.rightCurrent(), QString("view"));
    QVERIFY(dock.rightHidden());
    QCOMPARE(dock.collapsed(), QStringList{"view"});
    dock.setCollapsed("view", false);
    QVERIFY(dock.collapsed().isEmpty());
}

void TstDockLayout::currentFallsBackToAPanelOfTheArea()
{
    DockLayout dock;
    dock.setCurrent("right", "view");
    dock.movePanel("view", "left", 0);
    QCOMPARE(dock.rightCurrent(), QString("radio"));
}

void TstDockLayout::unknownNamesChangeNothing()
{
    DockLayout dock;
    const QString before = dock.format();
    dock.movePanel("scope", "left", 0);
    dock.movePanel("radio", "top", 0);
    dock.setMode("left", "grid");
    dock.setMode("top", "tabs");
    dock.setCurrent("left", "radio");   // not in the left area
    dock.setHidden("top", true);
    dock.setCollapsed("scope", true);
    QCOMPARE(dock.format(), before);
}

void TstDockLayout::noSignalWithoutAChange()
{
    DockLayout dock;
    QSignalSpy spy(&dock, &DockLayout::layoutChanged);
    dock.setMode("right", "stack");
    dock.setHidden("left", false);
    dock.movePanel("radio", "right", 0);
    QCOMPARE(spy.count(), 0);
    dock.setMode("right", "tabs");
    QCOMPARE(spy.count(), 1);
}

void TstDockLayout::draggingIsNotPartOfTheLayout()
{
    DockLayout dock;
    QSignalSpy layout(&dock, &DockLayout::layoutChanged);
    QSignalSpy dragging(&dock, &DockLayout::draggingChanged);
    const QString before = dock.format();
    dock.setDragging(true);
    dock.setDragging(true);
    QVERIFY(dock.dragging());
    QCOMPARE(dragging.count(), 1);
    QCOMPARE(layout.count(), 0);
    QCOMPARE(dock.format(), before);
}

void TstDockLayout::formatRoundTrips()
{
    DockLayout dock;
    dock.movePanel("view", "left", 0);
    dock.setMode("left", "tabs");
    dock.setHidden("right", true);
    dock.setCollapsed("radio", true);
    DockLayout other;
    other.restore(dock.format());
    QCOMPARE(other.format(), dock.format());
    QCOMPARE(other.leftPanels(), QStringList{"view"});
    QCOMPARE(other.leftMode(), QString("tabs"));
    QVERIFY(other.rightHidden());
    QCOMPARE(other.collapsed(), QStringList{"radio"});
}

void TstDockLayout::badTextRestoresTheDefault()
{
    const QString defaults = DockLayout().format();
    const QStringList bad{
        QString(),
        "garbage",
        "left=radio&leftMode=stack&leftHidden=0",   // right and the view are missing
        "left=radio&leftMode=stack&leftHidden=0&right=radio,view&rightMode=stack&rightHidden=0",   // twice
        "left=radio&leftMode=grid&leftHidden=0&right=view&rightMode=stack&rightHidden=0",   // bad mode
        "left=radio,scope&leftMode=stack&leftHidden=0&right=view&rightMode=stack&rightHidden=0",   // unknown
        "left=radio&leftMode=stack&leftHidden=0&right=view&rightMode=stack&rightHidden=0&collapsed=scope",
    };
    for (const QString &text : bad) {
        DockLayout dock;
        dock.movePanel("radio", "left", 0);   // a restore must undo this
        dock.restore(text);
        QCOMPARE(dock.format(), defaults);
    }
}

QTEST_APPLESS_MAIN(TstDockLayout)
#include "tst_dock_layout.moc"
