/*
 * Copyright (C) 2026 - Timo Könnecke <github.com/moWerk>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */
import QtQuick 2.6

// A message bubble's background: a rounded box in one colour whose corners
// may differ (Rectangle rounds all four alike, and two Rectangles on top
// of each other would darken a translucent colour where they overlap).
// sharpCorner names the corner with the small radius: "topLeft" for
// others' messages (where the name is), "bottomRight" for one's own, ""
// for none. The edge softens over one pixel, as RoundMask's. The color
// uniform arrives premultiplied (Qt 5's ShaderEffect): multiplying by its
// alpha again made the faint bubble colours vanish (0.9.6 test builds).
ShaderEffect {
    property color color
    property real radius
    property real sharpRadius
    property string sharpCorner
    // per corner, for the shader: top left, top right, bottom right, bottom left
    readonly property var corners: Qt.vector4d(sharpCorner === "topLeft" ? sharpRadius : radius, radius,
                                               sharpCorner === "bottomRight" ? sharpRadius : radius, radius)
    readonly property size box: Qt.size(width, height)
    fragmentShader: "
        varying highp vec2 qt_TexCoord0;
        uniform lowp vec4 color;
        uniform highp vec4 corners;
        uniform highp vec2 box;
        uniform lowp float qt_Opacity;
        void main() {
            highp vec2 p = (qt_TexCoord0 - vec2(0.5)) * box;
            highp float r = p.y < 0.0 ? (p.x < 0.0 ? corners.x : corners.y)
                                      : (p.x < 0.0 ? corners.w : corners.z);
            highp vec2 q = abs(p) - (box * 0.5 - vec2(r));
            highp float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
            // Qt hands a color uniform over premultiplied (r, g, b times a):
            // only the coverage and the opacity are multiplied in here
            gl_FragColor = color * ((1.0 - smoothstep(-1.0, 0.0, d)) * qt_Opacity);
        }"
}
