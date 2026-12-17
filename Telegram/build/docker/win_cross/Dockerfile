FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    curl \
    git \
    gnupg \
    lsb-release \
    software-properties-common \
    wget \
    && rm -rf /var/lib/apt/lists/*

# Install LLVM 19 (clang-cl, lld-link, llvm-lib, llvm-rc, llvm-ml, llvm-mt, llvm-readobj)
RUN apt-get update && apt-get install -y --no-install-recommends \
    clang-19 \
    lld-19 \
    llvm-19 \
    llvm-19-tools \
    cmake \
    ccache \
    ninja-build \
    meson \
    pkg-config \
    nasm \
    perl \
    python3 \
    python3-pip \
    unzip \
    xz-utils \
    patch \
    gperf \
    bison \
    flex \
    g++ \
    make \
    autoconf \
    automake \
    libtool \
    m4 \
    diffutils \
    file \
    mingw-w64-tools \
    mingw-w64-common \
    libgl-dev \
    libfontconfig-dev \
    libfreetype-dev \
    zlib1g-dev \
    libpng-dev \
    libjpeg-dev \
    libxcb1-dev \
    libx11-dev \
    && rm -rf /var/lib/apt/lists/*

# Create unversioned symlinks for LLVM 19 tools
RUN for tool in clang clang++ clang-cl lld lld-link llvm-lib llvm-ar llvm-rc llvm-ml llvm-mt llvm-readobj llvm-dlltool llvm-nm llvm-ranlib llvm-objcopy llvm-strip; do \
        if [ -x "/usr/bin/${tool}-19" ]; then \
            ln -sf "/usr/bin/${tool}-19" "/usr/local/bin/${tool}"; \
        fi; \
    done

# Install Rust toolchain matching Telegram/build/prepare/prepare.py + Windows MSVC targets
ENV RUSTUP_HOME=/opt/rustup \
    CARGO_HOME=/opt/cargo \
    PATH=/opt/cargo/bin:/usr/local/bin:/usr/bin:/bin

ARG RUST_TOOLCHAIN=1.96.1
RUN curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y --default-toolchain "${RUST_TOOLCHAIN}" --profile minimal \
    && rustup target add x86_64-pc-windows-msvc aarch64-pc-windows-msvc

# Install xwin and cargo-xwin
RUN cargo install --locked xwin cargo-xwin \
    && rm -rf /opt/cargo/registry/cache /opt/cargo/registry/src

COPY bin/nuget /usr/local/bin/nuget
COPY bin/midl /usr/local/bin/midl
COPY init_xwin.sh /usr/local/bin/init_xwin.sh
COPY idl_inc /opt/win_cross/idl_inc
COPY toolchain-win-clang-cl.cmake /opt/win_cross/toolchain-win-clang-cl.cmake
RUN chmod +x /usr/local/bin/nuget /usr/local/bin/midl /usr/local/bin/init_xwin.sh \
    && ln -sf /usr/bin/clang-19 /usr/local/bin/clang-cl \
    && rustup component add rust-src

WORKDIR /work/tdesktop
