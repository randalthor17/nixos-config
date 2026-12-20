{
  inputs,
  lib,
  pkgs,
  ...
}:

# Helium (Chromium-based, flake input). Flags / Chrome policies:
# programs.helium.{flags,policies}.
{
  imports = [ inputs.helium.homeModules.default ];
  programs.helium.enable = true;

  # Default browser (Zen stays installed, in "Open with"). Set with xdg-mime on
  # every switch rather than home-manager's xdg.mimeApps: that would make
  # ~/.config/mimeapps.list read-only, and apps register their own URL handlers
  # in it at runtime (Claude Code, Discord Phoenix, MATLAB).
  home.activation.heliumDefaultBrowser = lib.hm.dag.entryAfter [ "writeBoundary" ] ''
    run ${pkgs.xdg-utils}/bin/xdg-mime default helium.desktop \
      x-scheme-handler/http x-scheme-handler/https x-scheme-handler/chrome \
      x-scheme-handler/about x-scheme-handler/unknown \
      text/html application/xhtml+xml \
      application/x-extension-htm application/x-extension-html \
      application/x-extension-shtml application/x-extension-xhtml \
      application/x-extension-xht
  '';
}
