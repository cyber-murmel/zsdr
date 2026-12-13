// SPDX-License-Identifier: GPL-3.0-or-later
#include "view_span.h"

#include <QtTest>

class TstViewSpan : public QObject
{
    Q_OBJECT

private slots:
    void clampingKeepsSpanAndPositionInRange();
    void zoomInAboutTheCentreShrinksByTheStep();
    void zoomKeepsTheDataUnderTheAnchor();
    void zoomOutAtTheEdgeIsPushedInside();
    void zoomInStopsAtTheMinimumSpan();
    void zoomOutFromTheWholeDisplayStaysWhole();
    void dragMovesTheDataWithThePointer();
    void dragStopsAtTheEdges();
};

void TstViewSpan::clampingKeepsSpanAndPositionInRange()
{
    QCOMPARE(ViewSpan::clamped(-0.5, 0.25), (ViewSpan{0, 0.75}));
    QCOMPARE(ViewSpan::clamped(0.5, 1.5), (ViewSpan{0, 1}));   // span 1 fits only at 0
    const ViewSpan right = ViewSpan::clamped(0.9, 1.2);   // span 0.3 moved back inside
    QVERIFY(qAbs(right.start - 0.7) < 1e-12);
    QCOMPARE(right.end, 1.0);
    const ViewSpan tiny = ViewSpan::clamped(0.4, 0.4);
    QCOMPARE(tiny.span(), ViewSpan::MIN_SPAN);
}

void TstViewSpan::zoomInAboutTheCentreShrinksByTheStep()
{
    const ViewSpan zoomed = ViewSpan{}.zoomedAt(0.5, true);
    QCOMPARE(zoomed.span(), 1 / ViewSpan::ZOOM_STEP);
    QVERIFY(qAbs(zoomed.start - (1 - zoomed.span()) / 2) < 1e-12);
}

void TstViewSpan::zoomKeepsTheDataUnderTheAnchor()
{
    const ViewSpan view{0.2, 0.6};
    for (double fraction : {0.0, 0.1, 0.5, 0.9, 1.0}) {
        const ViewSpan zoomed = view.zoomedAt(fraction, true);
        QVERIFY2(qAbs(zoomed.dataFraction(fraction) - view.dataFraction(fraction)) < 1e-12, "in");
        const ViewSpan out = view.zoomedAt(fraction, false);
        QVERIFY2(qAbs(out.dataFraction(fraction) - view.dataFraction(fraction)) < 1e-12, "out");
        QCOMPARE(out.span(), view.span() * ViewSpan::ZOOM_STEP);
    }
}

void TstViewSpan::zoomOutAtTheEdgeIsPushedInside()
{
    const ViewSpan out = ViewSpan{0.0, 0.5}.zoomedAt(1.0, false);   // wants to grow right of the anchor at 0.5
    QVERIFY(out.start >= 0);
    QVERIFY(out.end <= 1);
    QCOMPARE(out.span(), 0.5 * ViewSpan::ZOOM_STEP);
}

void TstViewSpan::zoomInStopsAtTheMinimumSpan()
{
    ViewSpan view;
    for (int step = 0; step < 100; step++)
        view = view.zoomedAt(0.3, true);
    QCOMPARE(view.span(), ViewSpan::MIN_SPAN);
}

void TstViewSpan::zoomOutFromTheWholeDisplayStaysWhole()
{
    QCOMPARE(ViewSpan{}.zoomedAt(0.7, false), (ViewSpan{0, 1}));
}

void TstViewSpan::dragMovesTheDataWithThePointer()
{
    const ViewSpan view{0.25, 0.5};
    const ViewSpan dragged = view.draggedFrom(0.25, 0.4);   // a pointer moved 40 % of the plot to the right
    QVERIFY(qAbs(dragged.start - (0.25 - 0.4 * 0.25)) < 1e-12);
    QVERIFY(qAbs(dragged.span() - 0.25) < 1e-12);
}

void TstViewSpan::dragStopsAtTheEdges()
{
    const ViewSpan view{0.25, 0.5};
    QCOMPARE(view.draggedFrom(0.25, 5).start, 0.0);
    QCOMPARE(view.draggedFrom(0.25, -5).end, 1.0);
}

QTEST_APPLESS_MAIN(TstViewSpan)
#include "tst_view_span.moc"
