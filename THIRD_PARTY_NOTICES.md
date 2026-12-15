# Third-party software

POLYBRISK is free software under the GNU Affero General Public License v3.0
(see `LICENSE`). Its source code is available from the place you got this
copy from, and at https://github.com/cheebow/POLYBRISK. It is built with the
following software:

| Software | Used for | Licence | Source |
|---|---|---|---|
| JUCE 9 | Plugin framework (VST3, Audio Unit, standalone app, user interface) and the automated tests | GNU AGPL v3.0 | https://github.com/juce-framework/JUCE |
| CheebowAudioKit-Shared (the shared library of the CHEEBOW plug-in series, by CHEEBOW, the author of POLYBRISK; formerly named CheebowAudioKit-SDK) | Saving files without damaging existing ones, folder locks, reading files safely, checking the numbers in JSON text before it is parsed, the rules for shared preset folders, common parts of the user interface and of the host notifications | GNU AGPL v3.0 or later | https://github.com/cheebow/CheebowAudioKit-Shared (the commit is pinned in `CMakeLists.txt`) |

## Third-party code contained in JUCE

POLYBRISK is built with JUCE 9.0.6 (https://github.com/juce-framework/JUCE, commit
654bdbc7a9db0dae90849b44abe91f339e9f0768), used under the GNU AGPL v3.0. JUCE's
modules contain the third-party code listed below, which is compiled as part
of the plug-in and the standalone app (the linker may have removed parts that
POLYBRISK does not use).

- VST3 SDK 3.8.0: MIT. Copyright (c) 2025, Steinberg Media Technologies GmbH
- AudioUnitSDK 1.1.0: Apache License 2.0. Copyright Apple Inc.
- zlib 1.3.2: zlib licence. Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler
- libpng 1.6.58: PNG Reference Library License version 2. Copyright (c) The PNG Reference Library Authors and others (see the text)
- The Independent JPEG Group's JPEG software, release 10: IJG licence. Copyright (C) 1991-2026, Thomas G. Lane, Guido Vollbeding
- libwebp 1.6.0: BSD 3-Clause. Copyright (c) 2010, Google Inc.
- HarfBuzz 15.0.0: "Old MIT" licence. Copyright Google, Inc. and others (see the text)
- SheenBidi 2.9.0: Apache License 2.0. Copyright (C) 2014-2025 Muhammad Tayyab Akram
- LunaSVG 3.5.0 and PlutoVG 1.3.2: MIT. Copyright (c) 2020-2025 Samuel Ugochukwu
- libFLAC 1.5.0: BSD 3-Clause. Copyright (C) 2000-2009 Josh Coalson, Copyright (C) 2011-2023 Xiph.Org Foundation
- libogg and libvorbis 1.3.7: BSD 3-Clause. Copyright (c) 2002-2020 Xiph.Org Foundation
- libopus 1.6.1, opusfile and libopusenc: BSD 3-Clause. Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic, and others (see the texts)
- PreSonus plug-in extensions (header files): public domain (as stated by JUCE). PreSonus Software Ltd.

This software is based in part on the work of the Independent JPEG Group.

JUCE's code for LV2, ARA, AAX, VST2 and Unity plug-ins is not used.

## Full licence texts

The full licence texts of the software listed above are in
`licenses/ADDITIONAL_THIRD_PARTY_NOTICES.txt`. That file is, without any change,
the part that the installer of POLYBRISK 0.2.0 shows after the licence of POLYBRISK and
its third-party notices, and that ends the file `POLYBRISK-0.2.0-LICENSES.txt` on the
release page. Where it says "the list above", it means the table at the top of this
document.

## Other notes

VST is a registered trademark of Steinberg Media Technologies GmbH.
Audio Units is a trademark of Apple Inc.

No fonts are included: the user interface and the logo use the fonts
installed on the system.

No third-party audio samples are included. All sounds, including the 152
factory presets, are produced by the built-in synthesiser.
