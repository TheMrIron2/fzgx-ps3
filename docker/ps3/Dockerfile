# PS3 toolchain: a pinned ps3dev nightly (PPU GCC 13.2, SPU GCC 9.5) with a pinned PSL1GHT built over it.
# Its C compiler and driver are built again with the patches of upstream/ps3toolchain that the game's files need.
# In the repository: docker build -t fzgx-ps3dev:4 --build-context upstream=upstream docker/ps3
# To update: change the nightly tag and its sha256, and PSL1GHT_REV, then use a new image tag.
FROM ubuntu:24.04 AS base
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential ca-certificates git python3 bison flex \
    libelf-dev libgmp-dev libmpfr-dev libmpc-dev libssl-dev zlib1g-dev libzstd-dev \
    && rm -rf /var/lib/apt/lists/*

ENV PS3DEV=/usr/local/ps3dev PSL1GHT=/usr/local/ps3dev
ENV PATH=$PATH:/usr/local/ps3dev/bin:/usr/local/ps3dev/ppu/bin:/usr/local/ps3dev/spu/bin

ADD --checksum=sha256:12d83d5470f9e264aef710a9d088b1d8bc7b8c1074956f98f0f08809a930c9ed \
    https://github.com/ps3dev/ps3toolchain/releases/download/nightly-2026-12-17/ps3dev-linux-X64.tar.gz /tmp/ps3dev.tar.gz
RUN mkdir -p /tmp/x && tar -xzf /tmp/ps3dev.tar.gz -C /tmp/x \
    && mv "$(dirname "$(find /tmp/x -maxdepth 3 -type d -name ppu | head -1)")" $PS3DEV \
    && rm -rf /tmp/x /tmp/ps3dev.tar.gz && ppu-gcc --version && spu-gcc --version

FROM base AS gcc
ADD --checksum=sha256:e275e76442a6067341a27f04c5c6b83d8613144004c0413528863dc6b5c743da \
    https://ftp.gnu.org/gnu/gcc/gcc-13.2.0/gcc-13.2.0.tar.xz /tmp/gcc.tar.xz
ADD --checksum=sha256:13ac4a23f3330e03ba5267d662eacf38c4a91f51ba0eaef7583fd0fb53f7f995 \
    https://raw.githubusercontent.com/ps3dev/ps3toolchain/2b1016d70abbac8e0e5b41e8f7faca28bd7ff623/patches/gcc-13.2.0-PS3.patch /tmp/
COPY --from=upstream ps3toolchain/*.patch /tmp/upstream/
RUN tar -xJf /tmp/gcc.tar.xz -C /tmp && cd /tmp/gcc-13.2.0 && patch -p1 < /tmp/gcc-13.2.0-PS3.patch \
    && for p in fp-contract-on os-register-helpers mptr32 mlong32; do \
         patch -p1 < /tmp/upstream/gcc-13.2.0-$p.patch || exit 1; done \
    && mkdir /tmp/b && cd /tmp/b && ../gcc-13.2.0/configure --prefix=$PS3DEV/ppu --target=powerpc64-ps3-elf \
       --disable-libcc1 --disable-multilib --disable-nls --disable-shared --disable-bootstrap --enable-languages=c \
       --enable-checking=release --enable-long-double-128 --enable-lto --enable-threads --with-cpu=cell --with-newlib \
       --with-as=$PS3DEV/ppu/bin/powerpc64-ps3-elf-as --with-ld=$PS3DEV/ppu/bin/powerpc64-ps3-elf-ld --with-system-zlib \
    && make -j10 configure-gcc all-build all-libcpp all-libdecnumber all-libbacktrace all-libiberty all-libcody \
    && make -C gcc -j10 cc1 xgcc
RUN strip -o /cc1 /tmp/b/gcc/cc1 && strip -o /xgcc /tmp/b/gcc/xgcc

FROM base
COPY --from=gcc /cc1 $PS3DEV/ppu/libexec/gcc/powerpc64-ps3-elf/13.2.0/cc1
COPY --from=gcc /xgcc $PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc
RUN cp $PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc $PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc-13.2.0
ARG PSL1GHT_REV=4c139d9632e5ae610e71a5849813f7d9763bbe13
RUN git init -q /tmp/psl1ght && cd /tmp/psl1ght \
    && git fetch -q --depth 1 https://github.com/ps3dev/PSL1GHT.git $PSL1GHT_REV && git checkout -q FETCH_HEAD \
    && make install-ctrl && make -j8 && make install \
    && echo $PSL1GHT_REV > $PS3DEV/PSL1GHT_REV && rm -rf /tmp/psl1ght
WORKDIR /src
