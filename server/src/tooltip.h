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

#ifndef TOOLTIP_H
#define TOOLTIP_H

#include <HipeCore/QWebElement>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QTimer>

class QGraphicsWebView;
class QWebFrame;

//Shows the title attribute of the element under the pointer as a tooltip: a <div class="hipe-tooltip"> placed in the
//document of the app being hovered (a top-level window's or a framed app's), as the last child of its <html>, after
//<body>. It is position:fixed and kept inside the part of that app's viewport that is currently visible on screen,
//so it never strays into a neighbouring app's frame. Themes and apps style it with ordinary CSS rules for
//.hipe-tooltip; its placement, layering and pointer-transparency are set inline and can't be overridden. Its margins
//are space it keeps around itself: margin-top adds distance below the pointer, margin-bottom above it, and all four
//stay inside the visible area (room for a shadow).
//One per top-level window: every frame in the window shares the page that reports hovering.
class Tooltip : public QObject {
    Q_OBJECT
public:
    explicit Tooltip(QGraphicsWebView* view);
    ~Tooltip();

    void pointerMoved(const QPoint& viewportPos); //the pointer's position over the window's viewport.
    void pointerLeft();  //the pointer left the window.
    void dismiss();      //a press, key or wheel: hide, and stay hidden until the pointer reaches another title.

    static const char* defaultStyle(); //base CSS rules for the tooltip, which themes and apps can override.

private slots:
    void hovered(const QString& link, const QString& title, const QString& textContent);
    void show();

private:
    void hide();
    void visibleArea(QWebFrame* target, QPoint& origin, QRect& visible);

    QGraphicsWebView* view;
    QTimer wakeTimer;      //the pointer must rest this long on an element with a title before its tooltip shows.
    QPoint pos;            //latest pointer position, in the main frame's viewport.
    QString title;         //the title under the pointer, as last reported by the page ("" for none).
    bool suppressed = false;
    QWebElement element;   //the tooltip on show, or null.
};

#endif // TOOLTIP_H
