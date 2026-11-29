FROM debian:forky

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake pkg-config dpkg-dev desktop-file-utils \
    libx11-dev libxft-dev libfontconfig1-dev libcurl4-openssl-dev libjpeg-dev \
    libnode-dev libuv1-dev \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /opt/cryget
COPY CMakeLists.txt ./
COPY tests/ ./tests/
COPY src/ ./src/
COPY third_party/ ./third_party/
COPY assets/ ./assets/
COPY screenshots/linux-download-queue.png screenshots/linux-language-menu.png ./screenshots/
COPY scripts/build-linux.sh scripts/version.sh scripts/cryget.desktop scripts/cryget.metainfo.xml ./scripts/
ARG CRYGET_VERSION
RUN test -n "$CRYGET_VERSION"
ENV CRYGET_VERSION=$CRYGET_VERSION
RUN bash scripts/build-linux.sh
