# Host test image: scripts/host-test --container. Build context: patches/packages/mpd.
FROM ubuntu:24.04
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends build-essential pkg-config cmake ninja-build meson rsync ca-certificates curl xz-utils patch file libglib2.0-dev libpng-dev libjpeg-dev zlib1g-dev libasound2-dev libfmt-dev libflac-dev libmpg123-dev libvorbis-dev libopus-dev libsndfile1-dev libsoxr-dev libid3tag0-dev libavcodec-dev libavformat-dev libavutil-dev libexpat1-dev libavahi-client-dev mpc socat ffmpeg procps python3 python3-pytest python3-pytest-xdist python3-pytest-timeout python3-mutagen python3-gi gir1.2-glib-2.0 dbus libglib2.0-bin fonts-dejavu-core fonts-droid-fallback fontconfig && rm -rf /var/lib/apt/lists/*

WORKDIR /tmp/src
RUN curl -fsSLo libmpdclient.tar.xz https://www.musicpd.org/download/libmpdclient/2/libmpdclient-2.23.tar.xz && echo "4a1b6c7f783d8cac3d3b8e4cbe9ad021c45491e383de3b893ea4eedefbc71607  libmpdclient.tar.xz" | sha256sum -c && tar -xJf libmpdclient.tar.xz && meson setup --prefix=/usr/local --buildtype=release libmpdclient-2.23/build libmpdclient-2.23 && ninja -C libmpdclient-2.23/build install && ldconfig && rm -rf /tmp/src/*

COPY *.patch /tmp/mpd-patches/
RUN curl -fsSLo mpd.tar.xz https://www.musicpd.org/download/mpd/0.24/mpd-0.24.8.tar.xz && echo "1868aded6aabe6a02a6427ef1d3856b11370612afc53d28184533db53991d2f7  mpd.tar.xz" | sha256sum -c && tar -xJf mpd.tar.xz && for p in /tmp/mpd-patches/*.patch; do patch -d mpd-0.24.8 -p1 < "$p"; done && meson setup --prefix=/usr/local --buildtype=release --wrap-mode=nofallback --auto-features=disabled -Dalsa=enabled -Diconv=enabled -Dflac=enabled -Dmpg123=enabled -Dvorbis=enabled -Dopus=enabled -Dsndfile=enabled -Dffmpeg=enabled -Did3tag=enabled -Dsoxr=enabled -Dexpat=enabled -Dzlib=enabled -Ddsd=false -Dupnp=disabled -Dzeroconf=disabled -Ddocumentation=disabled -Dmanpages=false -Dhtml_manual=false mpd-0.24.8/build mpd-0.24.8 && ninja -C mpd-0.24.8/build install && rm -rf /tmp/src/* /tmp/mpd-patches

WORKDIR /
ENV LC_ALL=C.UTF-8 DISCUI_FONT=/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf DISCUI_CJK_FONT=/usr/share/fonts-droid-fallback/truetype/DroidSansFallback.ttf HOST_OUT_NAME=host-ctr DISC_PATCHED_MPD=1
