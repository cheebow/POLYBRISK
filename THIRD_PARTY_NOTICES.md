# Third-party software

POLYBRISK is free software under the GNU Affero General Public License v3.0
(see `LICENSE`). Its source code is available from the place you got this
copy from, and at https://github.com/cheebow/POLYBRISK. It is built with the
following software:

| Software | Used for | Licence | Source |
|---|---|---|---|
| JUCE 9 | Plugin framework (VST3, Audio Unit, standalone app, user interface) and the automated tests | GNU AGPL v3.0 | https://github.com/juce-framework/JUCE |
| CheebowAudioKit-Shared (the shared library of the CHEEBOW plug-in series, by CHEEBOW, the author of POLYBRISK; formerly named CheebowAudioKit-SDK) | Saving files without damaging existing ones, folder locks, reading files safely, checking the numbers in JSON text before it is parsed, the rules for shared preset folders, common parts of the user interface and of the host notifications | GNU AGPL v3.0 or later | https://github.com/cheebow/CheebowAudioKit-Shared (the commit is pinned in `CMakeLists.txt`) |

JUCE includes further third-party code (among it the VST3 SDK by Steinberg
Media Technologies GmbH and the Audio Unit SDK by Apple Inc.); their licence
texts are in the JUCE source tree.

VST is a registered trademark of Steinberg Media Technologies GmbH.
Audio Units is a trademark of Apple Inc.

No fonts are included: the user interface and the logo use the fonts
installed on the system.

No third-party audio samples are included. All sounds, including the 128
factory presets, are produced by the built-in synthesiser.
