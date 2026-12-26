import QtQuick

// Crisp vector SVG icon rendered via qt6-svg so icons stay sharp at any DPI
// and never depend on external icon fonts being installed in CI containers.
Item {
    id: root
    property string name: "printer"
    property color color: "#ffffff"
    property int size: 16

    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    function hexColor(c) {
        const r = Math.round(c.r * 255).toString(16).padStart(2, "0")
        const g = Math.round(c.g * 255).toString(16).padStart(2, "0")
        const b = Math.round(c.b * 255).toString(16).padStart(2, "0")
        return "%23" + r + g + b
    }

    function iconBody(iconName) {
        switch (iconName) {
        case "printer":
            return "<path d='M6 9V3h12v6'/><path d='M6 18H4a2 2 0 0 1-2-2v-5a2 2 0 0 1 2-2h16a2 2 0 0 1 2 2v5a2 2 0 0 1-2 2h-2'/><rect x='6' y='14' width='12' height='7' rx='1'/>"
        case "scanner":
            return "<path d='M4 11l14-6'/><rect x='3' y='13' width='18' height='7' rx='2'/><line x1='7' y1='16.5' x2='11' y2='16.5'/><circle cx='17' cy='16.5' r='1'/>"
        case "usb":
            return "<path d='M12 3v14'/><path d='M9 6l3-3 3 3'/><circle cx='12' cy='19' r='2'/><path d='M12 13l5-3V8'/><circle cx='17' cy='7' r='1.3'/><path d='M12 15l-5-3V9'/><rect x='5.8' y='7.3' width='2.4' height='2.4'/>"
        case "wifi":
            return "<path d='M5 12.55a11 11 0 0 1 14.08 0'/><path d='M8.53 16.11a6 6 0 0 1 6.95 0'/><circle cx='12' cy='19.5' r='1.2'/>"
        case "paper":
            return "<path d='M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z'/><polyline points='14 2 14 8 20 8'/>"
        case "pdf":
            return "<path d='M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z'/><polyline points='14 2 14 8 20 8'/><line x1='8' y1='13' x2='16' y2='13'/><line x1='8' y1='17' x2='13' y2='17'/>"
        case "image":
            return "<rect x='3' y='3' width='18' height='18' rx='2'/><circle cx='8.5' cy='8.5' r='1.5'/><polyline points='21 15 16 10 5 21'/>"
        case "text":
            return "<path d='M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z'/><polyline points='14 2 14 8 20 8'/><line x1='8' y1='13' x2='16' y2='13'/><line x1='8' y1='17' x2='16' y2='17'/>"
        case "doc":
            return "<path d='M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z'/><polyline points='14 2 14 8 20 8'/>"
        case "pause":
            return "<rect x='6' y='4' width='4' height='16' rx='1'/><rect x='14' y='4' width='4' height='16' rx='1'/>"
        case "play":
            return "<polygon points='6 4 20 12 6 20 6 4'/>"
        case "testpage":
            return "<path d='M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z'/><polyline points='14 2 14 8 20 8'/><polyline points='9 15 11 17 15 13'/>"
        case "palette":
            return "<circle cx='12' cy='12' r='9'/><circle cx='9' cy='10' r='1.2'/><circle cx='15' cy='10' r='1.2'/><circle cx='9.5' cy='15' r='1.2'/><circle cx='14.5' cy='15' r='1.2'/>"
        case "globe":
            return "<circle cx='12' cy='12' r='9'/><line x1='3' y1='12' x2='21' y2='12'/><path d='M12 3a13 13 0 0 1 0 18'/><path d='M12 3a13 13 0 0 0 0 18'/>"
        case "sliders":
            return "<line x1='4' y1='6' x2='20' y2='6'/><circle cx='9' cy='6' r='2'/><line x1='4' y1='12' x2='20' y2='12'/><circle cx='15' cy='12' r='2'/><line x1='4' y1='18' x2='20' y2='18'/><circle cx='10' cy='18' r='2'/>"
        case "trash":
            return "<polyline points='3 6 5 6 21 6'/><path d='M8 6V4a1 1 0 0 1 1-1h6a1 1 0 0 1 1 1v2'/><path d='M19 6l-1 14a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6'/>"
        case "upload":
            return "<path d='M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4'/><polyline points='17 8 12 3 7 8'/><line x1='12' y1='3' x2='12' y2='15'/>"
        case "folder":
            return "<path d='M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z'/>"
        case "open":
            return "<path d='M18 13v6a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h6'/><polyline points='15 3 21 3 21 9'/><line x1='10' y1='14' x2='21' y2='3'/>"
        case "refresh":
            return "<polyline points='23 4 23 10 17 10'/><path d='M20.49 15a9 9 0 1 1-2.12-9.36L23 10'/>"
        case "close":
            return "<line x1='18' y1='6' x2='6' y2='18'/><line x1='6' y1='6' x2='18' y2='18'/>"
        case "warning":
            return "<path d='M10.29 3.86L1.82 18a2 2 0 0 0 1.71 3h16.94a2 2 0 0 0 1.71-3L13.71 3.86a2 2 0 0 0-3.42 0z'/><line x1='12' y1='9' x2='12' y2='13'/><circle cx='12' cy='17' r='0.9'/>"
        case "moon":
            return "<path d='M21 12.79A9 9 0 1 1 11.21 3 7 7 0 0 0 21 12.79z'/>"
        case "offline":
            return "<line x1='2' y1='2' x2='22' y2='22'/><path d='M6 9V4h12v5'/><path d='M4 11v5a2 2 0 0 0 2 2h2'/><path d='M18 18h2a2 2 0 0 0 2-2v-5a2 2 0 0 0-2-2h-5'/>"
        case "reprint":
            return "<polyline points='1 4 1 10 7 10'/><path d='M3.51 15a9 9 0 1 0 2.13-9.36L1 10'/>"
        case "star":
            return "<polygon points='12 2 15.09 8.26 22 9.27 17 14.14 18.18 21.02 12 17.77 5.82 21.02 7 14.14 2 9.27 8.91 8.26 12 2'/>"
        case "check":
            return "<polyline points='20 6 9 17 4 12'/>"
        default:
            return "<circle cx='12' cy='12' r='8'/>"
        }
    }

    Image {
        anchors.fill: parent
        sourceSize.width: root.size * 2
        sourceSize.height: root.size * 2
        smooth: true
        mipmap: true
        fillMode: Image.PreserveAspectFit
        source: "data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='"
                + root.hexColor(root.color)
                + "' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
                + root.iconBody(root.name)
                + "</svg>"
    }
}
