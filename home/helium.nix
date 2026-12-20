{
  inputs,
  lib,
  pkgs,
  osConfig,
  ...
}:

# Helium (Chromium-based, flake input). Flags / Chrome policies:
# programs.helium.{flags,policies}.
#
# Look: colors and the UI font come from GTK (Dux's gtk.css and the GTK font
# from home/theming.nix) via the "GTK" theme. Web page fonts and sizes have no
# Chrome policy; they live in the profile's Preferences, which Helium rewrites
# on exit. So they are merged into it on every switch, when Helium is closed
# (like Zen's declared prefs, close it before switching).
let
  t = osConfig.theme;
  prefsFile = "$HOME/.config/net.imput.helium/Default/Preferences";

  # Web page sizes stay at Chromium's defaults (16px, monospace 13px): pages
  # are designed for them, unlike the desktop UI size in theme.fonts.size.
  prefs = {
    extensions.theme.system_theme = 1; # "GTK" theme: follow GTK colors
    webkit.webprefs = {
      default_font_size = 16;
      default_fixed_font_size = 13;
      fonts = {
        # Zyyy = "common" script, i.e. the default for all text
        standard.Zyyy = t.fonts.sans.name;
        sansserif.Zyyy = t.fonts.sans.name;
        serif.Zyyy = t.fonts.sans.name; # same as fontconfig's serif default
        fixed.Zyyy = t.fonts.mono.name;
      };
    };
  };
  prefsJson = pkgs.writeText "helium-prefs.json" (builtins.toJSON prefs);
in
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

  home.activation.heliumPrefs = lib.hm.dag.entryAfter [ "writeBoundary" ] ''
    if [ -f "${prefsFile}" ]; then
      if ${pkgs.procps}/bin/pgrep -u "$USER" -x helium >/dev/null; then
        warnEcho "Helium is running: its font prefs were not updated (close it and switch again)"
      else
        tmp="$(mktemp)"
        if ${pkgs.jq}/bin/jq --slurpfile p ${prefsJson} '. * $p[0]' "${prefsFile}" >"$tmp"; then
          run install -m 600 "$tmp" "${prefsFile}"
        fi
        rm -f "$tmp"
      fi
    fi
  '';
}
