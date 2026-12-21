FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends gcc-powerpc64-linux-gnu \
    libc6-dev-ppc64-cross g++-powerpc64-linux-gnu qemu-user make binutils-powerpc64-linux-gnu \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
