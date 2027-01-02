# Third-party notices

N2Engine itself is MIT-licensed (see `LICENSE.md`). This file lists the third-party code and data the
engine builds with, where each comes from and its licence, and holds the notices that some licences
require in a product's documentation. Each component's full licence text is in its own files or in its headers
(vendored code: the header or licence file under `external/`; fetched code: its source, downloaded at
configure time into the build tree). This file is a record of what the repository contains, not legal advice.

## Vendored (in this repository)

| Component | Path | Licence |
|---|---|---|
| stb_truetype 1.26 | `external/stb_truetype/` | MIT or public domain (Unlicense), at your choice |
| stb_vorbis 1.22 | `external/stb_vorbis/` | MIT or public domain (Unlicense), at your choice |
| stb_image 2.30 (nothings/stb commit `2c980bb`), with stb_image_write 1.16 for the tests only | `external/stb_image/` | MIT or public domain (Unlicense), at your choice |
| cgltf 1.15 (jkuhlmann/cgltf tag `v1.15`, which bundles jsmn) | `external/cgltf/` | MIT, Copyright (c) 2018-2021 Johannes Kuhlmann (`external/cgltf/LICENSE`; jsmn is MIT too) |
| ufbx 0.23.1 (ufbx/ufbx tag `v0.23.1`, single-file `ufbx.c` and `ufbx.h`; optional FBX and OBJ import, compiled only with `N2ENGINE_MODEL_UFBX`) | `external/ufbx/` | MIT or public domain (Unlicense), at your choice; Copyright (c) 2020 Samuli Raivio (`external/ufbx/LICENSE`) |
| Mbed TLS 3.6.7 (Mbed-TLS/mbedtls tag `mbedtls-3.6.7`, the 3.6 long-term-support line, unmodified: `library/` and `include/` only; optional TLS for the editor host, compiled only with `N2ENGINE_EDITOR_TLS`) | `external/mbedtls/` | Apache-2.0 OR GPL-2.0-or-later, at your choice; this project uses it under Apache-2.0 (`external/mbedtls/LICENSE`); source files carry "Copyright The Mbed TLS Contributors" |
| MikkTSpace (mmikk/MikkTSpace commit `3e895b4`, 2020-03-25; tangent generation for normal maps) | `external/mikktspace/` | zlib, Copyright (C) 2011 by Morten S. Mikkelsen (`external/mikktspace/LICENSE`, and the notice at the top of both files) |
| dr_libs (dr_wav 0.14.3, dr_flac 0.13.2, dr_mp3 0.7.3, as stated in the headers; the dr_mp3 header dates 0.7.3 "TBD", so it may be a pre-release snapshot) | `external/dr_libs/` | Public domain (Unlicense) or MIT-0, at your choice |
| Lua 5.4.8 with local patches (Copyright (C) 1994-2025 Lua.org, PUC-Rio; four N2Engine patches, each marked "N2Engine local patch" in the file: `vmfetch` in `lvm.c` counts a count hook down itself while no call of the hook is due, which changes its cost and not what it counts; the other two call a switch in the added files `external/lua/n2seed.h` and `external/lua/n2seed.c` (not part of Lua): `luai_makeseed` in `lstate.c`, and `randseed` in `lmathlib.c` (the initial `math.random` state); when a seed is configured (`determinism.luaSeed`) the string hash seed and the `math.random` state are a function of that seed alone, and when none is set (the default) those two behave exactly as upstream Lua; the fourth, `luaC_step` and `luaC_fullgc` in `lgc.c`, calls a function set through the added files `external/lua/n2gchook.h` and `external/lua/n2gchook.c` (not part of Lua) before and after the collector works, so the profiler can time it) | `external/lua/` | MIT (text at the end of `external/lua/lua.h`) |
| VulkanMemoryAllocator 3.4.0 (GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator tag `v3.4.0`, commit `3aa9212`, unmodified: the single header `vk_mem_alloc.h` and `LICENSE.txt`; GPU memory for the Vulkan renderer, compiled only with `N2ENGINE_RENDERER_VULKAN`) | `external/VulkanMemoryAllocator/` | MIT, Copyright (c) 2017-2026 Advanced Micro Devices, Inc. (`external/VulkanMemoryAllocator/LICENSE.txt`) |
| sol2 3.2.3 with local patches (Copyright (c) 2013-2020 Rapptz, ThePhD and contributors; two N2Engine patches to `sol.hpp`, each marked "N2Engine local patch" in the file: the `optional<T&>::emplace` body, because upstream calls a `construct()` that does not exist, a hard error under Clang, and a unique type name per lambda under GCC, because upstream gave every same-signature lambda one name and so one shared Lua metatable) | `external/sol2/` | MIT (text at the top of `sol.hpp`) |
| nlohmann/json 3.12.0 (Copyright (c) 2013-2025 Niels Lohmann) | `external/nlohmann/` | MIT (SPDX tag at the top of `json.hpp`) |
| TinySHA1 (Copyright (c) 2012-22 Saurav Mohapatra; no version is recorded in the header) | `external/TinySHA1/` | ISC-style permissive licence (in the header) |
| glad 0.1.36 (generated OpenGL loader, `gl` specification, generated 2025-09-14 per the banner of `glad.c`) | `external/glad/` | Generated code with no licence text of its own; `external/glad/include/KHR/khrplatform.h` carries the Khronos notice (Copyright (c) 2008-2018 The Khronos Group Inc., MIT-style) |
| Noto Sans Regular 2.015 (subset; the default font; embedded in every binary) | `engine/assets/fonts/` | SIL Open Font License 1.1, Copyright 2022 The Noto Project Authors (`engine/assets/fonts/OFL.txt`; this file is the OFL text and copyright notice for the embedded font) |
| PhysX headers (the headers only; the libraries are in the fetched table below) | `external/PhysX/physx/include/` | BSD 3-Clause, Copyright (c) 2008-2025 NVIDIA Corporation, Copyright (c) 2004-2008 AGEIA Technologies, Inc., Copyright (c) 2001-2004 NovodeX AG (all three lines in each header) |
| Jolt Physics 5.6.0 (jrouwe/JoltPhysics tag `v5.6.0`, commit `e77f175`, unmodified: the `Jolt/` directory and `LICENSE` only; a 3D physics library, built as a static library with its cross-platform deterministic option always on, and linked into the engine as its Jolt physics backend when `N2ENGINE_USE_JOLT` is ON; see `external/JoltPhysics/VENDORED.md`) | `external/JoltPhysics/` | MIT, Copyright 2021 Jorrit Rouwe (`external/JoltPhysics/LICENSE`; the source files carry `SPDX-FileCopyrightText` lines of Jorrit Rouwe with the year of each file, 2021 to 2026) |
| Box2D 3.2.0 (erincatto/box2d tag `v3.2.0`, commit `178495b`, unmodified: `src/`, `include/`, `LICENSE` and upstream's `shared/determinism.c` and `.h` only; a 2D physics library, built as a static library and linked into the engine when `N2ENGINE_USE_BOX2D` is ON, its default; see `external/box2d/VENDORED.md`) | `external/box2d/` | MIT, Copyright (c) 2022 Erin Catto (`external/box2d/LICENSE`) |
| Recast and Detour 1.6.0 (recastnavigation/recastnavigation tag `v1.6.0`, commit `6dc1667`, unmodified: the `Recast/` and `Detour/` directories and `License.txt` only; navigation meshes, built as a static library and linked into the engine when `N2ENGINE_USE_NAVIGATION` is ON, its default; see `external/recastnavigation/VENDORED.md`) | `external/recastnavigation/` | zlib, Copyright (c) 2009 Mikko Mononen (`external/recastnavigation/License.txt`) |
| HarfBuzz 15.2.0 (harfbuzz/harfbuzz tag `15.2.0`, unmodified: `src/harfbuzz.cc` and the files it includes, and `COPYING`; joins Arabic letters, compiled unless `N2ENGINE_USE_TEXTSHAPING` is off) | `external/harfbuzz/` | "Old MIT", Copyright (c) 2010-2022 Google, Inc. and others (`external/harfbuzz/COPYING`) |
| SheenBidi 3.1.0 (Tehreer/SheenBidi tag `v3.1.0`, unmodified: `Headers/`, `Source/`, `LICENSE` and `NOTICE`; the order of right-to-left text, compiled unless `N2ENGINE_USE_TEXTSHAPING` is off) | `external/SheenBidi/` | Apache License 2.0, Copyright (C) 2014-2026 Muhammad Tayyab Akram (`external/SheenBidi/LICENSE`, `NOTICE`) |
| Vazirmatn Regular (subset; the tests only, not shipped) | `tests/assets/fonts/` | SIL Open Font License 1.1, Copyright 2015 The Vazirmatn Project Authors (`tests/assets/fonts/Vazirmatn-OFL.txt`) |
| Test and demo assets (textures, `ui/icon.png`, `smoke_robot.gltf`, the test models) | `lua_project/assets/`, `tests/assets/` | This repository's own work, generated by `lua_project/tools/make_smoke_assets.py` and `tests/assets/models/make_sample_models.py`; under the repository licence (MIT, see `LICENSE.md`) |

## Fetched or downloaded at configure time

| Component | Where it comes from | Licence |
|---|---|---|
| GLFW 3.4 | `FetchContent` in `renderer/CMakeLists.txt` | zlib/libpng |
| SDL 3.4.22 (libsdl-org/SDL release source archive, unmodified; its joystick and gamepad code only, for gamepads on the desktop; with hidapi, used under its BSD-style licence) | Downloaded by `cmake/SdlGamepads.cmake` (checked against a pinned SHA-256) and built with the engine as a static library when `N2ENGINE_SDL_GAMEPADS` is ON, its default on Windows, Linux and macOS | zlib, Copyright (C) 1997-2026 Sam Lantinga (`LICENSE.txt` in its source tree); hidapi: Copyright (c) 2010 Alan Ott, Signal 11 Software (`src/hidapi/LICENSE.txt`) |
| OpenAL Soft 1.24.0 (kcat/openal-soft tag `1.24.0`, unmodified; source: <https://github.com/kcat/openal-soft/tree/1.24.0>) | `FetchContent` in the root `CMakeLists.txt` | GNU LGPL (see `COPYING` in its source tree); see "OpenAL Soft (LGPL)" below |
| NVIDIA PhysX 5.6.1 (libraries and DLLs; Copyright (c) 2008-2025 NVIDIA Corporation) | Downloaded from this repository's `physx-dependencies-windows-5.6.1` release (Windows: the slim `physx-windows-x86_64-5.6.1-slim.zip`, derived from the original `bin.zip` whose build recipe is unknown, SHA256 pinned in `cmake/PhysXWindowsHashes.cmake`) or `physx-dependencies-linux-5.6.1` release (Linux: static libraries built from the PhysX 107.3-omni-and-physx-5.6.1 tag, SHA256 pinned in `cmake/PhysXLinuxHashes.cmake`; each archive carries PhysX's `LICENSE.md`) into `external/PhysX/` when `N2ENGINE_USE_PHYSX` is ON (the headers are vendored in `external/PhysX/physx/include/`, see above), or, for the web (Emscripten) build, compiled from source by `scripts/web-build-physx.sh` (see "PhysX on the web" below). Any third-party notices shipped inside the native PhysX archives have not been verified | BSD 3-Clause |
| FreeType 2.13.3 (optional) | `FetchContent` in `text/CMakeLists.txt` when `N2ENGINE_TEXT_FREETYPE` is ON | FreeType License (FTL), chosen from FreeType's FTL / GPLv2 dual licence; credit below |
| glslang 15.3.0 (optional: only with `N2ENGINE_RUNTIME_SHADER_COMPILER`, off by default; the editor host and players that opt in to compiling user shaders on the device) | Downloaded by `cmake/Glslang.cmake` (the GitHub release source archive, checked against a pinned SHA-256) and built with the engine as static libraries `glslang`, `SPIRV` and `glslang-default-resource-limits` (no SPIRV-Tools, no HLSL, no tools); see "glslang (runtime shader compiler)" below | BSD 3-Clause (Copyright The Khronos Group Inc. and others), with the notices below |
| libvpx 1.17.0 (webmproject/libvpx tag `v1.17.0`, unmodified; VP9 only; optional) | Downloaded by `cmake/remote-play/CMakeLists.txt` (release source archive, checked against a pinned SHA-256) and built with its own build system as a static library, only when `N2ENGINE_REMOTE_PLAY` is ON (off by default; Linux editor hosts for remote Play, frontend #105) | BSD 3-Clause, Copyright (c) 2010 The WebM project authors (`LICENSE` in its source tree), with the WebM additional IP rights grant (`PATENTS`) |
| OpenH264 2.7.0 (cisco/openh264 tag `v2.7.0`, unmodified; optional) | Downloaded by `cmake/remote-play/CMakeLists.txt` (release source archive, checked against a pinned SHA-256) and built with its own build system as a static library, only when `N2ENGINE_REMOTE_PLAY` is ON (off by default; Linux editor hosts for remote Play, frontend #105) | BSD 2-Clause, Copyright (c) 2013 Cisco Systems (`LICENSE` in its source tree). Cisco's licence to the H.264 patents (MPEG LA) covers only the binaries Cisco itself distributes, not a library built from source as here: whoever ships a host built with this option and offers H.264 is responsible for that licence |
| SVT-AV1 4.3.1 (AOMediaCodec/SVT-AV1 tag `v4.3.1`, unmodified; the encoder library only; optional) | Downloaded by `cmake/remote-play/CMakeLists.txt` (release source archive, checked against a pinned SHA-256) and built with its own build system as a static library, only when `N2ENGINE_REMOTE_PLAY` is ON (off by default; Linux editor hosts for remote Play, frontend #105) | BSD 3-Clause Clear, Copyright (c) Alliance for Open Media and the SVT-AV1 contributors (`LICENSE.md` in its source tree), with the Alliance for Open Media Patent License 1.0 (`PATENTS.md`) |
| Opus 1.5.2 (the official xiph.org release tarball, unmodified; optional) | Downloaded by `cmake/remote-play/CMakeLists.txt` (release source archive, checked against a pinned SHA-256) and built with its own build system as a static library, only when `N2ENGINE_REMOTE_PLAY` is ON (off by default; Linux editor hosts for remote Play, frontend #105) | BSD 3-Clause, Copyright Xiph.Org Foundation, Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo, Mozilla, Amazon (`COPYING` in its source tree) |
| GoogleTest 1.17.0 (tests only, not shipped) | `FetchContent` in the root `CMakeLists.txt` when `N2ENGINE_BUILD_TESTS` is ON | BSD 3-Clause |
| Dawn (prebuilt `libwebgpu_dawn.a` and headers, release `v20261016.190333`, commit `67d4d6e64b0755d638f76549794692badfdbc8ab`; the WebGPU CI harness only, not shipped) | Downloaded by `cmake/DawnPrebuilt.cmake` when `N2ENGINE_RENDERER_WEBGPU` is ON (OFF by default, Linux x86_64 only), checked against a pinned SHA-256; see "Dawn (WebGPU CI harness)" below | BSD 3-Clause (Copyright The Dawn & Tint Authors), with the licences of the dependencies linked into the library |

## FreeType (optional)

Only builds configured with `-DN2ENGINE_TEXT_FREETYPE=ON` contain FreeType: CMake fetches
FreeType 2.13.3 and links it into the `text` library (see `docs/text.html#freetype`). FreeType is
dual-licensed (the FreeType License or the GNU GPL version 2); N2Engine uses it under the FreeType
License (FTL), which requires this credit in the documentation of any product
that includes it:

> Portions of this software are copyright © 2024 The FreeType Project (www.freetype.org).
> All rights reserved.

The full licence is `docs/FTL.TXT` in the FreeType source, also at
<https://gitlab.freedesktop.org/freetype/freetype/-/blob/VER-2-13-3/docs/FTL.TXT>.
The year in the credit is the year of the FreeType version used (the 2024 date of FreeType 2.13.3 is not recorded in this repository);
to be confirmed against the FreeType project's current guidance.
Builds with the option off (the default) contain no FreeType code and don't need this notice.

## OpenAL Soft (LGPL)

N2Engine uses OpenAL Soft 1.24.0 as an unmodified, dynamically linked library. CMake fetches it from
<https://github.com/kcat/openal-soft> at the tag `1.24.0` (root `CMakeLists.txt`, no patch step) and
builds it as a shared library (the CMake build sets no static type; on Linux `deploy/Dockerfile`
copies `libopenal.so*` next to the host; the Windows DLL name is to be confirmed), so it can be replaced by another build of OpenAL Soft. In an iOS app it is
`Frameworks/OpenALSoft.framework`; an app with another one there has to be signed again. The
corresponding source is at <https://github.com/kcat/openal-soft/tree/1.24.0>; its licence is `COPYING`
in that source tree. OpenAL Soft's source tree also bundles third-party code under its own licences;
see that repository. `licenses/OpenAL-Soft-LICENSE.txt` holds its licence, the notices of the code it bundles and the link
to its source, and goes wherever the library goes: beside a desktop player, into an iOS app's resources, into an APK's
`assets/` (by n2build) and into the Docker image's `/usr/local/share/doc/n2engine/`.
The build does not set a static library type for OpenAL Soft; changing it to a
static build would change this arrangement and this section would need revisiting.

## PhysX on the web

The web (Emscripten) build compiles PhysX from source instead of downloading an archive. `scripts/web-build-physx.sh`, run by
`cmake/PhysXWeb.cmake`, fetches <https://github.com/NVIDIA-Omniverse/PhysX> at the commit pinned in
`cmake/PhysXWebPin.cmake` (`09ff24f3279b735e672ff27b155cbf49f6296f4d`, tag `107.3-omni-and-physx-5.6.1`, PhysX 5.6.1) and
builds five static, CPU-only libraries (PhysX, PhysXCommon, PhysXFoundation, PhysXExtensions, PhysXPvdSDK) into
`external/PhysX/physx/bin/emscripten.wasm32` (git-ignored), together with a copy of that commit's headers. The source is
modified by six small patches, all in the script and each checked to have applied (the vendored headers in
`external/PhysX/physx/include` are not touched): `-Werror` is removed, two header guards and an overload are extended to
Emscripten (`PxMath.h`, `PxHash.h`), and three platform-glue lines of the foundation sources are changed (`FdUnixThread.cpp`,
`FdTempAllocator.cpp`, `FdUnixMutex.cpp`); docs/web-build.html lists them. PhysX's licence is BSD 3-Clause (Copyright (c)
2008-2025 NVIDIA Corporation), the same as for the native builds above. It requires the copyright notice, the conditions
and the disclaimer to be reproduced in the documentation or other materials that come with a binary distribution: the
build script copies PhysX's `LICENSE.md` next to the libraries, but the web package (`index.wasm` and the other files
the build produces) contains the compiled code and no licence text. Putting this file and the licence texts into
packages is the follow-up already named below. Dependencies: every file under `physx/source` and `physx/include` of the
pinned commit that has a copyright line names NVIDIA, AGEIA or NovodeX, except four Windows resource scripts that are
not built (found with `grep -rIl Copyright source include | xargs grep -L "NVIDIA|AGEIA|NovodeX"`); one file compiled into
PhysXCommon, `GuCookingVolumeIntegration.cpp`, says it is based on public domain code by Brian Mirtich and David Eberly,
which needs no notice. That search found no other third-party notice in the PhysX source the five libraries are built from.

## Dawn (WebGPU CI harness)

The option `N2ENGINE_RENDERER_WEBGPU` (OFF by default, and always OFF for the web build) builds the WebGPU renderer (`renderer/src/webgpu/`)
and its test program `webgpu_tests` against Dawn, the WebGPU implementation of Chrome. It is the native test harness of the backend
(design decision W8 of #155): no shipped binary (the editor host, the Docker image, the web package) is built with it, and the
backend cannot be selected at run time. `cmake/DawnPrebuilt.cmake` downloads Dawn's own prebuilt release archive for Linux
(<https://github.com/google/dawn/releases/tag/v20261016.190333>, `Dawn-67d4d6e64b0755d638f76549794692badfdbc8ab-ubuntu-latest-Release.tar.gz`,
SHA-256 `20ff88448def9645ceeff30911e07295aeb433be23e26180c96019b4300bff5a`, checked before it is used) and links only
`lib64/libwebgpu_dawn.a` with the `include/dawn` and `include/webgpu` headers: nothing of Dawn is vendored in this repository and
nothing is patched. Dawn is BSD 3-Clause, Copyright The Dawn & Tint Authors (the licence text is the header of every one of its files):

> Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following
> conditions are met: (1) Redistributions of source code must retain the above copyright notice, this list of conditions and the
> following disclaimer. (2) Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
> following disclaimer in the documentation and/or other materials provided with the distribution. (3) Neither the name of the
> copyright holder nor the names of its contributors may be used to endorse or promote products derived from this software without
> specific prior written permission. THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR
> IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
> DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY,
> OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
> OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
> NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

What else is inside `libwebgpu_dawn.a`, by the names of its object files (the archive holds 946; the list was read, not matched
against Dawn's `third_party` licence files one by one): Dawn's own code, with its Vulkan backend (the one the harness uses), its
OpenGL ES and Null backends (compiled in, not used); Tint, Dawn's shader compiler (BSD 3-Clause, the same authors); Abseil
(`cord`, `hash`, `city` and others: Apache 2.0); and SPIRV-Tools (the optimizer and validator: Apache 2.0) with the SPIRV-Headers
and Vulkan-Headers and the Khronos EGL headers it was compiled against (header-only: Apache 2.0, MIT or a Khronos licence, as each
header says). The archive has no Direct3D, Metal or Windows code. At run time Dawn loads `libvulkan` (the system's loader) and, in
CI, Mesa lavapipe (MIT) as the driver: CI tools, not shipped (see below).

## glslang (runtime shader compiler)

User shaders (`.n2shader`, orchestrator/proposals/user-shaders.md) are normally cooked at build time (`tools/n2shader`). A build with
`N2ENGINE_RUNTIME_SHADER_COMPILER=ON` also links glslang 15.3.0 (<https://github.com/KhronosGroup/glslang/releases/tag/15.3.0>, the source
archive pinned by SHA-256 in `cmake/Glslang.cmake`, nothing vendored or patched) so the engine can compile the GLSL of a user shader to
SPIR-V on the machine: only the `glslang`, `SPIRV` and `glslang-default-resource-limits` libraries are built (`ENABLE_OPT=OFF`: the
SPIRV-Tools optimizer is not used, so none of it is linked). The option is off by default and in every shipped configuration; when it is
on, a binary that links it carries glslang and must carry these notices. glslang's own `LICENSE.txt` is a collection: its main code is
BSD 3-Clause (Copyright 2002-2005 3Dlabs Inc., Ltd.; Copyright 2012-2013 NVIDIA Corporation; Copyright (C) 2013-2016 LunarG, Inc.;
Copyright (C) 2015-2020 Google, Inc.; Copyright (C) 2017, 2022-2024 Arm Limited; and others as the files say); the parts that reach a
build with these options are the GLSL front end (`glslang/`), the SPIR-V back end (`SPIRV/`, MIT-style notices of The Khronos Group Inc.
in its headers: the SPIR-V grammar headers) and the default resource limits (`glslang/ResourceLimits/`). Its Apache-2.0, MIT and
BSD-2-Clause parts (the GLSL test files, the `Test/` and `External/` folders and the build scripts) are not built here. The licence text
shipped with a binary that links it is glslang's `LICENSE.txt` of the pinned release.

## In a game with a C# plugin

A native plugin written in C# (`docs/scripting-lua.html#native-csharp`) contains .NET's runtime and the parts of its class library
that it uses, taken from NuGet when the plugin is built: `Microsoft.DotNet.ILCompiler` and the NativeAOT runtime 10.0.16 on the
desktop, and on the web `Microsoft.DotNet.ILCompiler.LLVM` 10.0.0-rc.1.26357.1 or, with `"csharp": "mono"`,
`Microsoft.NETCore.App.Runtime.Mono.browser-wasm` 10.0.16, which has zlib in it. .NET is MIT, Copyright (c) .NET Foundation and
Contributors; the packages carry a `THIRD-PARTY-NOTICES.TXT` for what .NET itself takes from others. Nothing of it is in this
repository or in a game without such a plugin, so its notices are the game's to ship.

## Not shipped

The test model `tests/assets/models/skeleton_minion.glb` is cut from "KayKit Character Pack: Skeletons (1.0)" by Kay Lousberg
(<https://www.kaylousberg.com>, <https://github.com/KayKit-Game-Assets/KayKit-Character-Pack-Skeletons-1.0>), CC0 1.0; the licence
text is beside it. Only the tests read it.

The Vulkan SDK and loader headers, Mesa lavapipe, the Khronos validation layers and glslang are build
or CI tools only. The Docker runtime image (`deploy/Dockerfile`) does not install them: it installs
only `libvulkan1` and other system libraries from the Ubuntu base image, which carry their own
licences, plus the engine host and the OpenAL Soft library.

Tint and naga validate the WebGPU shaders (`renderer/shaders/webgpu/*.wgsl`) in the CI job `wgsl (Tint, naga)` and are CI tools
only: nothing of them is vendored, fetched at configure time, linked into or shipped with the engine. Tint is the `bin/tint`
of Dawn's prebuilt release archive (tag `v20261016.190333`, commit `67d4d6e64b0755d638f76549794692badfdbc8ab`, downloaded by
`scripts/install-wgsl-validators.sh` and checked against a pinned SHA-256; the same archive the WebGPU CI harness links Dawn from,
see "Dawn (WebGPU CI harness)" above); n2build's shader cook also takes Tint from the same release, as a build tool on the developer's machine: `tools/n2build/lib/tint.mjs` downloads only `bin/tint` of the archive for the host's platform (the Windows archive is 119 MB for a 7.6 MB `tint.exe`), once, and keeps it only when its SHA-256 is the pinned one; it is never in a pack, a player or the editor. Dawn and Tint are BSD 3-Clause, Copyright The Dawn & Tint Authors, and the prebuilt binary
links Dawn's own dependencies (for example SPIRV-Tools and Abseil, under their own licences; not verified one by one). naga is naga-cli 30.0.1 (the wgpu project), built in the job from its crates.io source package, whose
SHA-256 is pinned, with `cargo install --locked`; MIT or Apache-2.0 (the `license` field of its `Cargo.toml`), and its dependencies
come from the package's own `Cargo.lock`.

The user-shader cook tool (`tools/n2shader`) runs glslang (`glslang-tools`), SPIRV-Tools (`spirv-tools`: `spirv-val`,
`spirv-dis`) and SPIRV-Cross (`spirv-cross`, `--reflect`) as separate processes, from the Vulkan SDK or the Ubuntu packages the
same CI job installs with apt. They are tools of the developer machine and of CI: nothing of them is vendored, linked into or
shipped with the engine or a game (their licences are those of their upstream projects: glslang BSD-3-Clause with notices,
SPIRV-Tools and SPIRV-Cross Apache-2.0; not verified one by one).

Copying this file and the other licence texts into the Docker image, release archives and packaged games is a
separate follow-up; only OpenAL Soft's licence is in them now.
