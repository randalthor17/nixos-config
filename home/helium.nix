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

  # Hardware video decode via VA-API (iHD, set in hosts/x1). Chromium leaves it
  # off on Linux without these. UHD 620 decodes H.264/VP9 but not AV1, so
  # YouTube AV1 streams still decode on the CPU.
  programs.helium.flags = [
    "--enable-features=AcceleratedVideoDecodeLinuxGL,AcceleratedVideoDecodeLinuxZeroCopyGL,AcceleratedVideoEncoder,VaapiIgnoreDriverChecks"
  ];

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

  # Chrome-installed web apps (e.g. Lingbao MK75 driver) get an Exec= line with
  # helium-wrapper's resolved store path (CHROME_WRAPPER), which dies at the next
  # Helium update + GC. Rewrite it to the profile path on every change.
  systemd.user.services.helium-fix-desktop = {
    Unit.Description = "Point Helium web-app shortcuts at the profile path";
    Service = {
      Type = "oneshot";
      ExecStart = toString (
        pkgs.writeShellScript "helium-fix-desktop" ''
          for f in "$HOME"/.local/share/applications/chrome-*.desktop "$HOME"/Desktop/chrome-*.desktop; do
            [ -f "$f" ] || continue
            # grep guard: sed -i bumps mtime, would retrigger the path unit forever
            ${pkgs.gnugrep}/bin/grep -qE '^Exec=/nix/store/[^ ]*/opt/helium/helium-wrapper' "$f" || continue
            ${pkgs.gnused}/bin/sed -i -E \
              "s|^Exec=/nix/store/[^ ]*/opt/helium/helium-wrapper|Exec=/etc/profiles/per-user/$USER/bin/helium|" "$f"
          done
        ''
      );
    };
    Install.WantedBy = [ "default.target" ];
  };
  systemd.user.paths.helium-fix-desktop = {
    Unit.Description = "Watch Helium web-app shortcuts";
    Path = {
      PathModified = [
        "%h/.local/share/applications"
        "%h/Desktop"
      ];
      Unit = "helium-fix-desktop.service";
    };
    Install.WantedBy = [ "paths.target" ];
  };
}
