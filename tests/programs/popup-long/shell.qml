import QtQuick
import Quickshell
import Quickshell.Internal

ShellRoot {
	ReloadPopup {
		failed: true
		errorString: {
			let s = "Failed to load configuration\n  shell.qml:12:5: Type Bar unavailable\n";
			for (let i = 1; i <= +Quickshell.env("LINES_N"); i++) s += `  modules/bar/Widget${i}.qml:${i * 7}:${i}: Cannot assign <b>string</b> to property "implicitWidth" & "x"\n`;
			return s + "  /home/someone/.config/quickshell/" + "a-rather-long-directory-name/".repeat(8) + "Last.qml:1:1: Expected token `}'";
		}
	}
}
