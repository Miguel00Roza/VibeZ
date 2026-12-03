# syntax=docker/dockerfile:1

# ---------------------------------------------------------------------------
# Shared source layer: the Windows Qt client is disabled, so the image needs
# only a C++ toolchain, CMake, Ninja and Opus.
# ---------------------------------------------------------------------------
FROM alpine:3.22 AS source

RUN apk add --no-cache build-base cmake ninja pkgconf opus-dev

WORKDIR /src
COPY . .

# ---------------------------------------------------------------------------
# Release build used by the runtime image.
# ---------------------------------------------------------------------------
FROM source AS build

RUN cmake -S . -B build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DVIBEZ_BUILD_CLIENT=OFF \
        -DBUILD_TESTING=OFF \
    && cmake --build build --parallel

# ---------------------------------------------------------------------------
# Optional test stage: `docker build --target test .`
# ---------------------------------------------------------------------------
FROM source AS test

RUN cmake -S . -B build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DVIBEZ_BUILD_CLIENT=OFF \
        -DBUILD_TESTING=ON \
    && cmake --build build --parallel \
    && ctest --test-dir build --output-on-failure

# ---------------------------------------------------------------------------
# Runtime stage: minimal image with only the server and its shared libraries.
# ---------------------------------------------------------------------------
FROM alpine:3.22 AS runtime

RUN apk add --no-cache libstdc++ opus \
    && addgroup -S vibez \
    && adduser -S -G vibez -H -h /var/lib/vibez vibez

COPY --from=build /src/build/VibeZServer /usr/local/bin/VibeZServer
COPY docker/vibez-server.ini /etc/vibez/vibez-server.ini
COPY docker/entrypoint.sh /usr/local/bin/vibez-entrypoint

RUN chmod +x /usr/local/bin/vibez-entrypoint \
    && mkdir -p /var/lib/vibez \
    && chown -R vibez:vibez /var/lib/vibez

USER vibez
WORKDIR /var/lib/vibez

# Voice/control/video (TCP), the same port for media relay (UDP) and the web viewer.
EXPOSE 28765/tcp
EXPOSE 28765/udp
EXPOSE 8080/tcp

# docker stop sends SIGTERM, which the server turns into a graceful shutdown.
STOPSIGNAL SIGTERM

ENTRYPOINT ["/usr/local/bin/vibez-entrypoint"]
