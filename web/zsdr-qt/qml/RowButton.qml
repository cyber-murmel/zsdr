// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Material

// A button as high as the rows of the panels. Material insets a button by 6 px at the top and the bottom: with 32 px
// rows it would look flat.
Button {
    topInset: 0
    bottomInset: 0
    implicitHeight: 32
}
