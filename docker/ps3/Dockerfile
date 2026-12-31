# PS3 toolchain: a pinned ps3dev nightly (PPU GCC 13.2, SPU GCC 9.5) with a pinned PSL1GHT built over it.
# The compilers are the release's own: what the game's files need besides is a plugin, tools/ptr4, which ps3/Makefile builds with g++.
# In the repository: docker build -t fzgx-ps3dev:5 docker/ps3
# To update: change the nightly tag and its sha256, and PSL1GHT_REV, then use a new image tag.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential ca-certificates git python3 \
    libelf-dev libgmp-dev libmpfr-dev libmpc-dev libssl-dev zlib1g-dev libzstd-dev \
    && rm -rf /var/lib/apt/lists/*

ENV PS3DEV=/usr/local/ps3dev PSL1GHT=/usr/local/ps3dev
ENV PATH=$PATH:/usr/local/ps3dev/bin:/usr/local/ps3dev/ppu/bin:/usr/local/ps3dev/spu/bin

ADD --checksum=sha256:12d83d5470f9e264aef710a9d088b1d8bc7b8c1074956f98f0f08809a930c9ed \
    https://github.com/ps3dev/ps3toolchain/releases/download/nightly-2026-12-17/ps3dev-linux-X64.tar.gz /tmp/ps3dev.tar.gz
RUN mkdir -p /tmp/x && tar -xzf /tmp/ps3dev.tar.gz -C /tmp/x \
    && mv "$(dirname "$(find /tmp/x -maxdepth 3 -type d -name ppu | head -1)")" $PS3DEV \
    && rm -rf /tmp/x /tmp/ps3dev.tar.gz && ppu-gcc --version && spu-gcc --version

ARG PSL1GHT_REV=4c139d9632e5ae610e71a5849813f7d9763bbe13
RUN git init -q /tmp/psl1ght && cd /tmp/psl1ght \
    && git fetch -q --depth 1 https://github.com/ps3dev/PSL1GHT.git $PSL1GHT_REV && git checkout -q FETCH_HEAD \
    && make install-ctrl && make -j8 && make install \
    && echo $PSL1GHT_REV > $PS3DEV/PSL1GHT_REV && rm -rf /tmp/psl1ght
WORKDIR /src
