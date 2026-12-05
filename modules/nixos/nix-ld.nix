{ pkgs, ... }:

# nix-ld: run prebuilt, non-Nix Linux binaries (downloaded tools, .NET/Electron
# apps, language servers fetched by editors, pip/npm wheels with native code).
# It replaces the /lib64/ld-linux-x86-64.so.2 stub with a loader that reads
# NIX_LD / NIX_LD_LIBRARY_PATH (set system-wide by the module) and resolves
# libraries from the set below, so no LD_LIBRARY_PATH or steam-run wrappers.
#
# The module always adds a base set (zlib, zstd, libstdc++, curl, openssl,
# libssh, bzip2, xz, libxml2, systemd, ...); this list is merged on top.
# A binary that still fails: `ldd ./binary | grep 'not found'`, add the package.
{
  programs.nix-ld = {
    enable = true;
    libraries = with pkgs; [
      # Core / misc runtime
      glib
      dbus
      expat
      libuuid
      libffi
      icu # .NET globalization
      krb5
      libnotify
      libsecret

      # Graphics
      libGL
      libdrm
      libgbm
      libva
      vulkan-loader
      wayland
      libxkbcommon

      # GTK / text rendering
      gtk3
      pango
      cairo
      gdk-pixbuf
      atk
      at-spi2-atk
      at-spi2-core
      fontconfig
      freetype

      # X11 (XWayland apps)
      libx11
      libxext
      libxrender
      libxi
      libxrandr
      libxcursor
      libxcomposite
      libxdamage
      libxfixes
      libxtst
      libxscrnsaver
      libxcb
      libice
      libsm

      # Audio
      alsa-lib
      libpulseaudio
      pipewire

      # Chromium/Electron runtime
      nss
      nspr
      cups
    ];
  };
}
