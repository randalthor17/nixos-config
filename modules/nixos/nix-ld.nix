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

      # GStreamer (Sunbird's screen-share video dlopens libgstreamer-1.0.so.0).
      # Plugins land in lib/gstreamer-1.0 of the nix-ld env; see sessionVariables.
      gst_all_1.gstreamer
      gst_all_1.gst-plugins-base
      gst_all_1.gst-plugins-good
      gst_all_1.gst-plugins-bad
      gst_all_1.gst-plugins-ugly
      gst_all_1.gst-libav

      # Chromium/Electron runtime
      nss
      nspr
      cups
    ];
  };

  # A Nix-built libgstreamer only looks for plugins in its own store path, so
  # non-Nix binaries loading it through nix-ld find no elements without this.
  # Nix-wrapped apps prepend their own plugin path and are unaffected.
  environment.sessionVariables.GST_PLUGIN_SYSTEM_PATH_1_0 = "/run/current-system/sw/share/nix-ld/lib/gstreamer-1.0";
}
