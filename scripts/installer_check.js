// The installation check of the POLYBRISK installer (scripts/package.sh puts this text into the installer; docs/DECISIONS.md D-111).
// Installer runs polybriskInstallationCheck() before it installs anything. The check only reads. It refuses, and nothing is
// installed or changed, when one of the three places POLYBRISK installs to holds something that is not POLYBRISK:
//   - a bundle with another bundle identifier (another product that happens to have the same name), or
//   - something that is not a bundle at all (a plain folder or a file with that name).
// Without the check, Installer replaces whatever has that name. An installed POLYBRISK (any version) and an empty place are fine.
// @NAME@ and @BUNDLE_ID@ are filled in by scripts/package.sh. Tests: scripts/test_installer_check.sh.
var POLYBRISK_NAME = "@NAME@";
var POLYBRISK_BUNDLE_ID = "@BUNDLE_ID@";
var POLYBRISK_PLACES = [
    "/Library/Audio/Plug-Ins/VST3/" + POLYBRISK_NAME + ".vst3",
    "/Library/Audio/Plug-Ins/Components/" + POLYBRISK_NAME + ".component",
    "/Applications/" + POLYBRISK_NAME + ".app"
];

// Returns null when the installation may go on, otherwise { title, message }.
// existsAtPath(path) -> bool; bundleAtPath(path) -> the bundle's Info.plist values, or null when it is not a bundle.
function polybriskInstallProblem(places, existsAtPath, bundleAtPath) {
    for (var i = 0; i < places.length; i++) {
        if (!existsAtPath(places[i])) continue;
        var info = bundleAtPath(places[i]);
        var found = info && info.CFBundleIdentifier ? String(info.CFBundleIdentifier) : "";
        if (found === POLYBRISK_BUNDLE_ID) continue;
        return {
            title: "Something that is not " + POLYBRISK_NAME + " is in the way",
            message: places[i] + " exists, but it is not " + POLYBRISK_NAME +
                     (found === "" ? " (it has no bundle identifier)" : " (its identifier is " + found + ")") +
                     ". Installing would replace it, so nothing was installed or changed. " +
                     "Move it somewhere else or rename it, then run this installer again."
        };
    }
    return null;
}

// The entry point named in <installation-check script="polybriskInstallationCheck()"/>.
function polybriskInstallationCheck() {
    var problem = polybriskInstallProblem(POLYBRISK_PLACES,
                                       function (path) { return system.files.fileExistsAtPath(path); },
                                       function (path) { return system.files.bundleAtPath(path); });
    if (problem === null) return true;
    my.result.title = problem.title;
    my.result.message = problem.message;
    my.result.type = "Fatal";
    return false;
}
