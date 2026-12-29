import QtQuick
Item {
	id: t
	function show(v) { try { const r = v(); return typeof r === "object" && r !== null ? String(r) : typeof r + " " + r } catch (e) { return "ERR " + e.message } }
	property var results: {
		const out = [];
		const s = Qt.styleHints;
		out.push(["accentColor", "colorScheme", "cursorFlashTime", "fontSmoothingGamma", "keyboardAutoRepeatRateF", "keyboardInputInterval", "menuSelectionWraps", "mouseDoubleClickDistance", "mouseDoubleClickInterval", "mousePressAndHoldInterval", "mouseQuickSelectionThreshold", "passwordMaskCharacter", "passwordMaskDelay", "setFocusOnTouchRelease", "showIsFullScreen", "showIsMaximized", "showShortcutsInContextMenus", "contextMenuTrigger", "singleClickActivation", "startDragDistance", "startDragTime", "startDragVelocity", "tabFocusBehavior", "touchDoubleTapDistance", "useHoverEffects", "useRtlExtensions", "wheelScrollLines", "keyboardAutoRepeatRate"].map(k => k + "=" + typeof s[k] + ":" + s[k]).join(" "));
		const im = Qt.inputMethod;
		out.push(["visible", "animating", "locale", "inputDirection", "anchorRectangle", "cursorRectangle", "inputItemClipRectangle", "keyboardRectangle", "show", "hide", "commit", "reset", "update", "invokeAction"].map(k => k + "=" + typeof im[k] + ":" + (typeof im[k] === "function" || k === "locale" ? "" : im[k])).join(" "));
		out.push(show(() => Qt.escapeHtml("<a href=\"x\">&'b'</a>")));
		out.push(show(() => (Qt.fontFamilies().length > 0) + " " + typeof Qt.fontFamilies()[0]));
		const c = Qt.createComponent("QtQuick", "Rectangle"), r = c.createObject(t, {width: 7}), b = Qt.createComponent("QtQuick", "NoSuchType");
		out.push(c.status + " " + r.width + " " + b.status);
		out.push(["Key_Launch0", "Key_Hyper_L", "Key_AltGr", "ItemIsEnabled", "ItemIsSelectable", "WindowDoesNotAcceptFocus", "Sheet", "CaseInsensitive", "Monday", "red", "transparent", "RFC2822Date", "LocalTime", "XAxis", "ToolButtonIconOnly", "EnterKeyDone", "ImhDialableCharactersOnly", "TextSelectableByMouse", "WindowMinimized", "DefaultLocaleShortDate", "BypassGraphicsProxyWidget", "SmoothTransformation", "NoBrush", "TopLeftCorner"].map(k => k + "=" + Qt[k]).join(" "));
		return out;
	}
}
