// run: 200
import QtQuick
import QtCore
Item { id: root; property var results: []
	Component.onCompleted: { const P = StandardPaths, r = root.results, home = String(P.writableLocation(P.HomeLocation)), s = u => String(u).replace(home, "~"), all = l => Array.from(l).map(s).join("|")
		for (const n of ["DesktopLocation", "DocumentsLocation", "FontsLocation", "ApplicationsLocation", "MusicLocation", "MoviesLocation", "PicturesLocation", "TempLocation", "HomeLocation", "GenericDataLocation", "ConfigLocation", "DownloadLocation", "GenericCacheLocation", "GenericConfigLocation", "PublicShareLocation", "TemplatesLocation", "GenericStateLocation"])
			r.push(n + " " + P[n] + " " + s(P.writableLocation(P[n])) + " " + all(P.standardLocations(P[n])) + " " + P.displayName(P[n]))
		for (const n of ["AppLocalDataLocation", "CacheLocation", "RuntimeLocation", "AppDataLocation", "AppConfigLocation", "StateLocation"]) r.push(n + " " + P[n] + " " + P.displayName(P[n]))
		r.push([P.LocateFile, P.LocateDirectory, "[" + P.writableLocation(99) + "]", "[" + P.displayName(99) + "]"].join())
		r.push([P.findExecutable("sh"), P.findExecutable("nope-x"), P.findExecutable("sh", ["/usr/bin"]), P.findExecutable("/usr/bin/sh"), P.findExecutable(""), P.findExecutable("sh", ["/nope"])].join("|"))
		r.push([s(P.locate(P.HomeLocation, "nope")), s(P.locate(P.HomeLocation, "", P.LocateDirectory)), P.locate(P.GenericDataLocation, "applications", P.LocateDirectory), P.locate(P.GenericDataLocation, "applications"), all(P.locateAll(P.GenericDataLocation, "applications", P.LocateDirectory)), all(P.locateAll(P.HomeLocation, "zz"))].join(";"))
	}
}
