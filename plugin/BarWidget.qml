import QtQuick
import qs.Commons
import qs.Ui

// A small "Aa" button on the bar that opens the Omarchy ClearType desktop app.
BarWidget {
  id: root
  moduleName: "copy0401.cleartype"

  function launch() {
    if (root.bar) root.bar.run("omarchy-cleartype")
  }

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: root.vertical ? "A" : "Aa"
    fixedHeight: root.vertical ? Style.bar.iconSlot : -1
    horizontalMargin: root.vertical ? 4 : 8.5
    tooltipText: "Omarchy ClearType"
    onPressed: root.launch()
  }
}
