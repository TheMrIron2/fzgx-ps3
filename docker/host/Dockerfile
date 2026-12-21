# Host tests: the PS3 image, plus a big-endian PPC64 Linux compiler and QEMU. ps3dev's GCC compiles the game's files in the
# tests too: only it takes 4-byte pointers (mode(SI)), and both compilers use the ELFv1 ABI. Build docker/ps3 first.
FROM fzgx-ps3dev:1
RUN apt-get update && apt-get install -y --no-install-recommends gcc-powerpc64-linux-gnu \
    libc6-dev-ppc64-cross g++-powerpc64-linux-gnu qemu-user make binutils-powerpc64-linux-gnu \
    && rm -rf /var/lib/apt/lists/*
