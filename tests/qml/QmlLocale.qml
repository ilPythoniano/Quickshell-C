import QtQuick
Item {
	id: t
	function show(v) { try { const r = v(); return typeof r === "object" && r !== null ? String(r) : typeof r + " " + r } catch (e) { return "ERR " + e.message } }
	property var results: {
		const out = [];
		for (const n of ["C", "en_US", "it_IT", "de_DE", "xx_YY", "it", "ru_RU", "he_IL"]) {
			const l = Qt.locale(n);
			out.push(n + ": " + [l.name, l.decimalPoint, l.groupSeparator, l.amText, l.pmText, l.percent, l.negativeSign, l.positiveSign, l.zeroDigit, l.exponential, l.firstDayOfWeek, l.weekDays, l.measurementSystem, l.textDirection, l.nativeLanguageName, l.nativeTerritoryName, l.nativeCountryName, l.uiLanguages, l.numberOptions].map(x => show(() => x)).join(" ; "));
			out.push(n + " fmt: " + [0, 1, 2].map(f => l.dateFormat(f) + " # " + l.timeFormat(f) + " # " + l.dateTimeFormat(f)).join(" ## "));
			out.push(n + " cur: " + [0, 1, 2].map(f => show(() => l.currencySymbol(f))).join(" ; ") + " " + l.createSeparatedList(["a", "b", "c"]) + " / " + l.createSeparatedList(["a", "b"]) + " / " + l.createSeparatedList(["a"]));
			out.push(n + " names: " + [0, 1, 2].map(f => l.dayName(1, f) + "," + l.dayName(0, f) + "," + l.dayName(7, f) + "," + l.monthName(4, f) + "," + l.standaloneDayName(1, f) + "," + l.standaloneMonthName(4, f)).join(" ## "));
			const d = new Date(2025, 2, 9, 7, 5, 3);
			out.push(n + " date: " + [d.toLocaleDateString(l, 0), d.toLocaleDateString(l, 1), d.toLocaleDateString(l, 2), d.toLocaleTimeString(l, 1), d.toLocaleString(l, 1), d.toLocaleDateString(l, "dddd d MMMM"), l.toString(d, "ddd MMM"), d.toLocaleDateString(l)].join(" # "));
			out.push(n + " num: " + [(1234567.891).toLocaleString(l), (1234.5).toLocaleString(l, "f", 1), l.toString(1234), l.toString(1234.5), l.toString(1234.5, "f", 3), l.toString(-1234), (12.5).toLocaleCurrencyString(l), (12.5).toLocaleCurrencyString(l, "X"), l.formattedDataSize(123456)].join(" # "));
		}
		out.push(["LongFormat", "ShortFormat", "NarrowFormat", "MetricSystem", "ImperialSystem", "ImperialUSSystem", "ImperialUKSystem", "Sunday", "Monday", "Saturday", "CurrencyIsoCode", "CurrencySymbol", "CurrencyDisplayName", "DataSizeIecFormat", "DataSizeTraditionalFormat", "DataSizeSIFormat", "DefaultNumberOptions", "OmitGroupSeparator", "RejectGroupSeparator"].map(k => k + "=" + Locale[k]).join(" "));
		out.push([Number.fromLocaleString, "a"].map(x => typeof x).join(" "));
		out.push(show(() => Number.fromLocaleString(Qt.locale("en_US"), "1,234.5")));
		return out;
	}
}
