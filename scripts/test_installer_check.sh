#!/bin/zsh
# Tests the installation check of the installer (scripts/installer_check.js, D-111) with made-up contents of the three
# install places (JavaScript for Automation: nothing is installed and nothing is read from the disk).
#   scripts/test_installer_check.sh
# Exit code: 0 when every check passed, 1 otherwise.
set -euo pipefail
JS=${0:A:h}/installer_check.js
run() {   # <what is there: path=identifier,…  ("-" as the identifier: not a bundle)> <expected: ok|stop> [<text the message must contain>]
    osascript -l JavaScript - "$JS" "$1" "$2" "${3:-}" <<'JXA'
ObjC.import('Foundation');
function run(argv) {
    var text = $.NSString.stringWithContentsOfFileEncodingError(argv[0], $.NSUTF8StringEncoding, null).js;
    text = text.replace(/@NAME@/g, "POLYBRISK").replace(/@BUNDLE_ID@/g, "info.cheebow.polybrisk");
    eval(text);
    var there = {};
    if (argv[1] !== "") argv[1].split(",").forEach(function (item) { var kv = item.split("="); there[kv[0]] = kv[1]; });
    var problem = polybriskInstallProblem(POLYBRISK_PLACES,
        function (path) { return there.hasOwnProperty(path); },
        function (path) { return there[path] && there[path] !== "-" ? { CFBundleIdentifier: there[path] } : null; });
    var got = problem === null ? "ok" : "stop";
    var good = got === argv[2] && (argv[3] === "" || (problem !== null && problem.message.indexOf(argv[3]) >= 0));
    return (good ? "PASS " : "FAIL ") + "[" + argv[1] + "]: " + got + (problem ? " (" + problem.message + ")" : "");
}
JXA
}
V=/Library/Audio/Plug-Ins/VST3/POLYBRISK.vst3 A=/Library/Audio/Plug-Ins/Components/POLYBRISK.component P=/Applications/POLYBRISK.app
ID=info.cheebow.polybrisk
results=(
  "$(run '' ok)"
  "$(run "$V=$ID,$A=$ID,$P=$ID" ok)"
  "$(run "$A=$ID" ok)"
  "$(run "$V=com.example.other" stop "$V")"
  "$(run "$V=$ID,$A=$ID,$P=com.example.other" stop "$P")"
  "$(run "$A=com.example.other" stop "its identifier is com.example.other")"
  "$(run "$V=-" stop "no bundle identifier")"
  "$(run "$V=$ID,$P=-" stop "$P")"
  "$(run "$V=info.cheebow.polybrisk.dev" stop "$V")"
  "$(run "/Library/Audio/Plug-Ins/VST3/Other.vst3=com.example.other" ok)"
)
# The text goes into the installer's distribution file inside CDATA, and only calls that read are allowed there
grep -Eq 'function[[:space:]]+polybriskInstallationCheck[[:space:]]*\(' "$JS" && ! grep -q ']]>' "$JS" \
    && results+=("PASS the entry point is polybriskInstallationCheck() and the script fits in CDATA") \
    || results+=("FAIL scripts/package.sh needs function polybriskInstallationCheck() and no ]]>")
calls=$(grep -v '^[[:space:]]*//' "$JS" | grep -Eo 'system\.[A-Za-z.]+' | sort -u | tr '\n' ' ')
[ "$calls" = "system.files.bundleAtPath system.files.fileExistsAtPath " ] \
    && results+=("PASS the only system calls are the two that read") \
    || results+=("FAIL unexpected system calls: $calls")
printf '%s\n' "${results[@]}"
passed=(${(M)results:#PASS *})
failed=$(( ${#results} - ${#passed} ))
echo "${#passed} passed, $failed failed"
[ "$failed" -eq 0 ]
