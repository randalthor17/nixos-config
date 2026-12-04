{
  config,
  lib,
  pkgs,
  ...
}:

# MATLAB lives in ~/Matlab and runs inside the "matlab" distrobox (Ubuntu 24.04,
# created by ./setup-matlab-box.sh). Home is shared, so the same path works inside
# and outside the container.
let
  matlabDir = "${config.home.homeDirectory}/Matlab";
  # distrobox forwards the host's Nix session env into the container. Those paths
  # (LD_LIBRARY_PATH -> Nix alsa-lib built against a newer glibc, Qt/GTK plugin dirs,
  # QT_QPA_PLATFORM=wayland) break MATLAB's own bundled libs, so drop them.
  scrub = lib.concatMapStringsSep " " (v: "-u ${v}") [
    "LD_LIBRARY_PATH"
    "QT_PLUGIN_PATH"
    "QML2_IMPORT_PATH"
    "QT_QPA_PLATFORM"
    "QTWEBKIT_PLUGIN_PATH"
    "GTK_PATH"
    "GIO_EXTRA_MODULES"
    "LOCALE_ARCHIVE"
    "LOCALE_ARCHIVE_2_27"
  ];
in
{
  home.packages = [ pkgs.distrobox ]; # needs podman, see modules/nixos/services.nix

  xdg.desktopEntries.launch-matlab = {
    name = "Launch Matlab";
    genericName = "Technical Computing";
    exec = "${pkgs.distrobox}/bin/distrobox enter matlab -- env ${scrub} QT_QPA_PLATFORM=xcb ${matlabDir}/bin/matlab -desktop";
    icon = "${matlabDir}/bin/glnxa64/cef_resources/matlab_icon.png";
    terminal = false;
    categories = [
      "Development"
      "Science"
      "Math"
    ];
    settings.StartupWMClass = "MATLAB R2025a";
  };
}
