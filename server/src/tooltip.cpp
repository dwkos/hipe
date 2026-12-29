/*  Copyright (c) 2026 Daniel Kos, General Development Systems

    This file is part of Hipe.

    Hipe is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Hipe is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Hipe.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "tooltip.h"

#include <HipeCore/QGraphicsWebView>
#include <HipeCore/QWebFrame>
#include <HipeCore/QWebPage>
#include <QList>
#include <QRect>
#include <algorithm>
#include <cmath>

namespace {
const int wakeDelay = 700;     //ms the pointer must rest before a tooltip shows (as Qt's own tooltips).
const int belowPointer = 24;   //px from the pointer's hot spot down to the tooltip, clear of the pointer itself.
const int abovePointer = 4;    //px between the pointer and the tooltip when it has to go above instead.
}

Tooltip::Tooltip(QGraphicsWebView* view) : QObject(view), view(view)
{
    wakeTimer.setSingleShot(true);
    wakeTimer.setInterval(wakeDelay);
    connect(&wakeTimer, &QTimer::timeout, this, &Tooltip::show);
    //The page reports the title under the pointer whenever it changes, for every frame in it. (WebKit's own route to
    //a native tooltip ends at QWebPage, which has no QWidget view under a QGraphicsWebView, so it never shows.)
    connect(view->page(), &QWebPage::linkHovered, this, &Tooltip::hovered);
}

Tooltip::~Tooltip()
{
    hide();
}

const char* Tooltip::defaultStyle()
{
    //Ahead of the theme, so a theme or app can restyle any of it (display:none turns tooltips off).
    return ".hipe-tooltip {display:block; margin:0; padding:0.1em 0.35em; border:1px solid InfoText;"
           " background-color:InfoBackground; color:InfoText; white-space:pre-wrap; overflow:hidden;"
           " box-sizing:border-box; text-align:left; text-indent:0; font-style:normal; font-weight:normal;"
           " text-decoration:none; opacity:1;}\n";
}

void Tooltip::hovered(const QString&, const QString& newTitle, const QString&)
{
    if(newTitle == title) return;
    title = newTitle;
    suppressed = false; //a new title under the pointer: the last press no longer applies.
    if(title.isEmpty()) {
        wakeTimer.stop();
        hide();
    } else if(!element.isNull()) {
        show(); //already showing one: switch to the new title straight away.
    } else {
        wakeTimer.start();
    }
}

void Tooltip::pointerMoved(const QPoint& viewportPos)
{
    if(viewportPos == pos && wakeTimer.isActive()) return; //not a real move (see WebGraphicsView::reportPointer()).
    pos = viewportPos;
    //Moving within the same element leaves a shown tooltip where it is, and restarts the wait for one not yet shown.
    if(element.isNull() && !title.isEmpty() && !suppressed)
        wakeTimer.start();
}

void Tooltip::pointerLeft()
{
    title.clear();
    wakeTimer.stop();
    hide();
}

void Tooltip::dismiss()
{
    suppressed = true;
    wakeTimer.stop();
    hide();
}

void Tooltip::hide()
{
    if(element.isNull()) return;
    element.removeFromDocument(); //harmless if the document has been replaced since.
    element = QWebElement();
}

//Where a frame's viewport sits in the window (origin) and the part of it that is visible there (visible, in window
//coordinates): every frame on the way down clips what it holds. A child frame's geometry is in its parent's page
//coordinates. Scroll bars aren't part of the visible content, and a position:fixed element is placed within what's
//left. A frame outside the window's page gives an empty area.
void Tooltip::visibleArea(QWebFrame* target, QPoint& origin, QRect& visible)
{
    QList<QWebFrame*> chain;
    for(QWebFrame* f = target; f; f = f->parentFrame()) chain.prepend(f);
    origin = QPoint(0, 0);
    visible = QRect();
    if(chain.first() != view->page()->mainFrame()) return;
    for(int i = 0; i < chain.size(); i++) {
        QWebFrame* f = chain[i];
        QRect g = f->geometry();
        if(i > 0) origin += g.topLeft() - chain[i-1]->scrollPosition();
        QRect r(origin, g.size());
        r.setWidth(r.width() - f->scrollBarGeometry(Qt::Vertical).width());
        r.setHeight(r.height() - f->scrollBarGeometry(Qt::Horizontal).height());
        visible = (i == 0) ? r : visible.intersected(r);
    }
}

void Tooltip::show()
{
    hide();
    if(suppressed || title.isEmpty()) return;

    //The text is the title the page reported for the pointer's position. The hit test only says which frame's
    //document to put the tooltip in: it ignores clipping, so it can land in part of a framed app's page that runs
    //past its frame, out of sight. Until the pointer is inside the frame's visible area, its parent is used instead.
    QWebFrame* mainFrame = view->page()->mainFrame();
    QWebFrame* target = mainFrame->hitTestContent(pos).frame();
    if(!target) return;
    QPoint origin;
    QRect visible;
    for(;;) {
        visibleArea(target, origin, visible);
        if(target == mainFrame || visible.contains(pos)) break;
        target = target->parentFrame();
        if(!target) return;
    }
    if(visible.isEmpty()) return;
    QWebElement html = target->documentElement();
    if(html.isNull()) return;
    QString text = title;
    QRect vis = visible.translated(-origin); //in the target frame's viewport, as position:fixed measures.
    QPoint p = pos - origin;

    //Markup parsed straight into <html> is dropped, so it's made at the end of <body> and moved out at once, before
    //anything else can see it there.
    QWebElement body = html.findFirst("body");
    if(body.isNull()) return;
    body.appendInside("<div class=\"hipe-tooltip\"></div>");
    element = body.lastChild();
    if(!element.isNull()) html.appendInside(element);
    if(element.isNull() || !element.hasClass("hipe-tooltip")) { element = QWebElement(); return; }
    element.setPlainText(text);

    //The theme's margins are space the tooltip keeps around itself (for a shadow, or more distance from the
    //pointer): the whole margin box is placed and kept in the visible area. left/top place the margin box's corner.
    int mw = 0, mh = 0; //the margins' total width and height.
    //width: the border box's width once measured, so the text wraps the same wherever the tooltip ends up (0 while
    //measuring: as wide as the text, up to the visible area's width).
    auto place = [&](int x, int y, int width, bool visibleNow) {
        element.setAttribute("style", QString(
            "position:fixed !important; left:%1px !important; top:%2px !important; right:auto !important;"
            " bottom:auto !important; max-width:%3px !important; max-height:%4px !important;"
            " z-index:2147483647 !important; pointer-events:none !important; -webkit-user-select:none !important;"
            " float:none !important; -webkit-transform:none !important; visibility:%5 !important;%6")
            .arg(x).arg(y).arg(std::max(0, vis.width() - mw)).arg(std::max(0, vis.height() - mh))
            .arg(visibleNow ? "visible" : "hidden")
            .arg(width > 0 ? QString(" width:%1px !important; box-sizing:border-box !important;").arg(width)
                           : QString()));
    };
    auto margin = [&](const char* side) {
        return (int) std::ceil(element.styleProperty(side, QWebElement::ComputedStyle).remove("px").toDouble());
    };

    place(vis.left(), vis.top(), 0, false); //measure it first, capped to the visible area.
    int ml = margin("margin-left"), mt = margin("margin-top"), mb = margin("margin-bottom");
    mw = ml + margin("margin-right"); mh = mt + mb;
    place(vis.left(), vis.top(), 0, false); //again, with the cap less the margins.
    int w = (int) element.offsetWidth(), h = (int) element.offsetHeight();
    if(w <= 0 || h <= 0) { hide(); return; } //styled away (display:none), or nothing to show.
    int borderWidth = w;
    w += mw; h += mh;

    int x = p.x() - ml; //the border box starts at the pointer, its margin to the left of it.
    int y = p.y() + belowPointer;
    if(y + h > vis.bottom() + 1) y = p.y() - abovePointer - h; //no room below: above the pointer.
    x = std::max(vis.left(), std::min(x, vis.right() + 1 - w));
    y = std::max(vis.top(), std::min(y, vis.bottom() + 1 - h));
    place(x, y, borderWidth, true);
}
