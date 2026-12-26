# Third-party software

The released binaries of MadoiTotemPole contain or use the following software.

| Software | Version | License | Copyright holder | Source |
|---|---|---|---|---|
| JUCE | 9.0.6 | AGPL-3.0 (also available under a commercial license) | Raw Material Software Limited | https://github.com/juce-framework/JUCE/tree/9.0.6 |
| VST 3 SDK (bundled with JUCE) | the version bundled with JUCE 9.0.6 | MIT (text below) | Steinberg Media Technologies GmbH | https://github.com/juce-framework/JUCE/tree/9.0.6/modules/juce_audio_processors_headless/format_types/VST3_SDK |
| libobs (headers; the DLL is provided by OBS Studio) | 33.0.1 | GPL-2.0-or-later | OBS Project contributors | https://github.com/obsproject/obs-studio/tree/33.0.1 |
| Qt (headers; the DLLs are provided by OBS Studio) | 6.11.1 | LGPL-3.0 (also available under GPL and commercial licenses) | The Qt Company Ltd. and other contributors | https://github.com/obsproject/obs-deps/releases/tag/2026-10-23 |

JUCE itself bundles further open source libraries. They are listed in the
JUCE source tree linked above.

The installer is made with Inno Setup (Copyright (C) Jordan Russell, portions by
Martijn Laan; Inno Setup License, https://jrsoftware.org/files/is/license.txt).

OBS Studio is a trademark of the OBS Project. VST is a trademark of Steinberg
Media Technologies GmbH. MadoiTotemPole is not affiliated with or endorsed by
these companies and organizations.

## VST 3 SDK license

```
//-----------------------------------------------------------------------------
MIT License

Copyright (c) 2025, Steinberg Media Technologies GmbH

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

//---------------------------------------------------------------------------------```
