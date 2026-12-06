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
import Sailfish.Silica 1.0

// Which microphone a USB device's calls use (CallRoute::setMic): its own,
// or the phone's. Asked once per device, remembered, and changed in the
// call's route list. The phone's until chosen: a USB-C dongle reports a
// microphone whether or not its plug has one.
Row {
    id: choice

    // the device, an entry of CallRoute's routes ({ key, headsetMic, ... })
    property var device
    property var route

    spacing: Theme.paddingMedium

    Button {
        width: (choice.width - choice.spacing) / 2
        //: Call page, microphone choice button: the headset's own microphone
        //% "Headset"
        text: qsTrId("rustrx-bt-voip-mic-headset")
        // Silica's button lights only while pressed: the choice in the
        // highlight colour, on the highlight background, the other fainter
        // than Silica's own (the ambience's colours, both)
        readonly property bool chosen: !!choice.device && choice.device.headsetMic
        color: chosen ? Theme.highlightColor : Theme.primaryColor
        backgroundColor: chosen ? Theme.rgba(Theme.highlightBackgroundColor, Theme.highlightBackgroundOpacity)
                                : Theme.rgba(Theme.primaryColor, Theme.opacityFaint / 2)
        onClicked: choice.route.setMic(choice.device.key, true)
    }
    Button {
        width: (choice.width - choice.spacing) / 2
        //: Call page, microphone choice button: the phone's microphone
        //% "Phone"
        text: qsTrId("rustrx-bt-voip-mic-phone")
        // Silica's button lights only while pressed: the choice in the
        // highlight colour, on the highlight background, the other fainter
        // than Silica's own (the ambience's colours, both)
        readonly property bool chosen: !!choice.device && !choice.device.headsetMic
        color: chosen ? Theme.highlightColor : Theme.primaryColor
        backgroundColor: chosen ? Theme.rgba(Theme.highlightBackgroundColor, Theme.highlightBackgroundOpacity)
                                : Theme.rgba(Theme.primaryColor, Theme.opacityFaint / 2)
        onClicked: choice.route.setMic(choice.device.key, false)
    }
}
