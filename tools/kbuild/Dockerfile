# The kernel-module toolchain (tools/build-kobo-kmod.sh; the Kindle's tools/kindle/build-kmod.sh): gcc 4.9 for armhf,
# as close as Ubuntu has to the kernel's own (Linaro GCC 4.9-2017.01, /proc/version). amd64: the cross packages exist
# only there.
FROM ubuntu:16.04
RUN apt-get update && apt-get install -y --no-install-recommends gcc-4.9-arm-linux-gnueabihf gcc-arm-linux-gnueabihf make bc libc6-dev gcc binutils-arm-linux-gnueabihf ca-certificates xz-utils perl python && rm -rf /var/lib/apt/lists/*
