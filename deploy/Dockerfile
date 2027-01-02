# syntax=docker/dockerfile:1
#
# The N2Engine editor host (N2EditorHost) on Ubuntu 24.04, for x86_64 and arm64 (docker buildx build --platform
# linux/amd64,linux/arm64 works; each architecture builds natively or under emulation).
#
# Build from the repository root:   docker build -f deploy/Dockerfile -t n2editorhost .
# Run it: see docs/editor.html#linux-host (a project volume, a token, a loopback-only published port).
#
# The build steps are the ones of the "linux (Release, x86_64, Clang)" CI job: Clang 20 from apt.llvm.org on the
# libstdc++ 14 headers (--gcc-install-dir). GCC-built hosts also work (the GCC 14 CI leg runs the same tests and smoke
# tests). PhysX is ON: CMake downloads the pinned static archive for the architecture (SHA256-checked, from this
# repository's releases) and links it into the host, so the runtime image needs nothing extra for physics. On arm64 the
# math library runs its scalar code (no NEON).

FROM ubuntu:24.04 AS build

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates curl git \
 && install -d -m 0755 /etc/apt/keyrings \
 && curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key -o /etc/apt/keyrings/apt.llvm.org.asc \
 && echo "deb [signed-by=/etc/apt/keyrings/apt.llvm.org.asc] http://apt.llvm.org/noble/ llvm-toolchain-noble-20 main" > /etc/apt/sources.list.d/llvm.list \
 && apt-get update \
 && apt-get install -y --no-install-recommends clang-20 libstdc++-14-dev cmake ninja-build python3 \
        libvulkan-dev mesa-vulkan-drivers vulkan-validationlayers glslang-tools libgl-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libasound2-dev \
        make nasm \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

# The Deterministic network preset needs a backend that declares CrossPlatform determinism: Jolt, built with the strict
# floating-point profile (docs/physics.html#network-refusal). So the image has both (N2ENGINE_DETERMINISTIC=ON, the
# default): PhysX stays the default backend, a project picks Jolt with physics.backend. On x86_64 (no -march, so no FMA
# instruction) the strict profile changes no instruction of the engine; Jolt adds its library to the host (the measured
# cost is in docs/editor.html#linux-host). --build-arg N2ENGINE_DETERMINISTIC=OFF builds the image without either.
ARG N2ENGINE_DETERMINISTIC=ON
# Remote Play (--stream-token-env): the video and Opus encoders, fetched at their pinned versions and built with nasm
# (cmake/remote-play; THIRD_PARTY_NOTICES.md has their licences, OpenH264's patent note included).
# --build-arg N2ENGINE_REMOTE_PLAY=OFF leaves them out.
ARG N2ENGINE_REMOTE_PLAY=ON
# uname -m is x86_64 or aarch64, the directory name GCC's libstdc++ 14 lives under on each
ENV CC=clang-20 CXX=clang++-20
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_CXX_FLAGS="--gcc-install-dir=/usr/lib/gcc/$(uname -m)-linux-gnu/14" \
        -DN2ENGINE_BUILD_TESTS=OFF -DN2ENGINE_USE_PHYSX=ON \
        -DN2ENGINE_USE_JOLT=${N2ENGINE_DETERMINISTIC} -DN2ENGINE_STRICT_FP=${N2ENGINE_DETERMINISTIC} \
        -DN2ENGINE_EDITOR_TLS=ON -DN2ENGINE_TEXT_FREETYPE=ON -DN2ENGINE_MODEL_UFBX=ON \
        -DN2ENGINE_REMOTE_PLAY=${N2ENGINE_REMOTE_PLAY} \
 && cmake --build build --parallel --target N2EditorHost \
 && mkdir /openal-libs && cp -a build/lib/libopenal.so* /openal-libs/

FROM ubuntu:24.04 AS runtime

# Shared libraries the host links (the X11, GL and ALSA ones come with the renderer and audio; with --renderer
# software nothing opens a window or a sound device). The ldd check below fails the build if one is missing.
# mesa-vulkan-drivers is lavapipe, so --renderer vulkan draws without a GPU: what a streamed 3D game needs.
# libatomic1 is for the remote play codecs.
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
 && apt-get install -y --no-install-recommends libstdc++6 libatomic1 libgl1 libvulkan1 mesa-vulkan-drivers libx11-6 libxrandr2 libxinerama1 libxcursor1 libxi6 libasound2t64 \
 && rm -rf /var/lib/apt/lists/*

COPY --from=build /src/build/bin/N2EditorHost /usr/local/bin/N2EditorHost
# OpenAL Soft is built as a shared library next to the host (the build tree is its rpath, which the image does not have)
COPY --from=build /openal-libs/ /usr/local/lib/
COPY --from=build /src/licenses/ /usr/local/share/doc/n2engine/
RUN ldconfig && ldd /usr/local/bin/N2EditorHost | (! grep "not found")

# A non-root user. XDG_DATA_HOME is where the host keeps its TLS identity (<XDG_DATA_HOME>/n2engine/editor-tls); with
# neither XDG_DATA_HOME nor HOME set, --tls refuses to start. Both folders are volumes, owned by the user, so a new
# named volume starts out writable.
RUN useradd --system --uid 10001 --home-dir /var/lib/n2engine --shell /usr/sbin/nologin n2 \
 && install -d -o n2 -g n2 -m 0750 /project /var/lib/n2engine
ENV XDG_DATA_HOME=/var/lib/n2engine \
    ALSOFT_DRIVERS=null
VOLUME ["/project", "/var/lib/n2engine"]
USER n2
WORKDIR /project

# Inside a container the host must listen on 0.0.0.0 for a published port to reach it; keep that port on the Docker
# host's loopback (-p 127.0.0.1:9999:9999) and put an SSH tunnel or a TLS proxy in front. Without N2_EDITOR_TOKEN set
# (docker run -e N2_EDITOR_TOKEN, or --env-file) the host refuses to start rather than run without authentication. A
# non-loopback --bind without a token and --tls is refused too (--insecure-bind overrides that; the image never uses it).
# More than one person: per-user tokens in a file instead (docs/editor.html#exposed-host). The file must be owned by the
# container user n2 (uid 10001) and mode 0400 or 0600: the host refuses one its group or others can read, and a Docker
# secret's default mode (0444) is that. Replace the whole command, since arguments after the image name replace CMD:
#   --bind 0.0.0.0 --port 9999 --project /project --renderer software --tls --tokens-file /run/secrets/n2_tokens
# docker kill -s HUP <container> makes it re-read the file. docker run --rm n2editorhost --new-token alice editor makes a token.
# Do not add --exit-on-stdin-eof: a container's stdin is /dev/null or closed and the host would exit at once.
EXPOSE 9999
ENTRYPOINT ["N2EditorHost"]
CMD ["--bind", "0.0.0.0", "--port", "9999", "--project", "/project", "--renderer", "software", "--tls", "--token-env", "N2_EDITOR_TOKEN"]
