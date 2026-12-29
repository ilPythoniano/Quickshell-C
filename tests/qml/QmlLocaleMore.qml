import QtQuick
Item {
	id: root
	property var results: []
	function s(n, f) { let r; try { const v = f(); r = Array.isArray(v) ? v.map(String).join("|") : String(v) } catch (e) { r = "ERR " + e.message } results.push(n + "=" + r) }
	Component.onCompleted: {
		for (const n of ["en_US", "it_IT", "de_DE", "C"]) {
			const l = Qt.locale(n)
			s(n, () => [l.name, l.firstDayOfWeek, l.measurementSystem, l.textDirection, l.numberOptions, l.weekDays, l.dayName(1), l.standaloneDayName(0, Locale.ShortFormat), l.standaloneMonthName(0), l.nativeLanguageName])
		}
		s("enums", () => [Locale.Sunday, Locale.Monday, Locale.Saturday, Locale.MetricSystem, Locale.ImperialUSSystem, Locale.OmitGroupSeparator, Locale.RejectGroupSeparator, Locale.Italian, Locale.English, Locale.UnitedStates])
		s("easing", () => Easing.InQuad)
		s("policy", () => [Keys.BeforeItem, Keys.AfterItem, KeyNavigation.AfterItem, Font.StyleItalic, IntValidator.Acceptable, StandardKey.ExactMatch, GraphicsInfo.Vulkan, Image.HandleDPR, Item.ItemIsFocusScope, Flickable.AlignTop, Image.Nope, Locale.Nope, "Italian" in Locale])
	}
}
