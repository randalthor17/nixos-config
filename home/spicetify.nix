{
  config,
  inputs,
  lib,
  pkgs,
  ...
}:

# Spotify + Spicetify, colored live from Dux's wallpaper palette.
#
# spicetify works by patching Spotify's own files, so Spotify must be writable:
# a per-user Flatpak (~/.local/share/flatpak), not the read-only store copy
# spicetify-nix builds. On every Dux theme change, matugen renders the "matugen"
# color scheme into the Sleek theme (user template: Dux runs the templates in
# ~/.config/matugen/config.toml, Settings -> Theme -> "Run user templates") and
# spicetify-refresh re-applies it.
#
# First time: start Spotify once (it creates its prefs), then change the
# wallpaper or theme in Dux, or run `spicetify-refresh`.
let
  spotifyId = "com.spotify.Client";
  spotifyPath = "${config.xdg.dataHome}/flatpak/app/${spotifyId}/x86_64/stable/active/files/extra/share/spotify";
  prefsPath = "${config.home.homeDirectory}/.var/app/${spotifyId}/config/spotify/prefs";
  spicetifyDir = "${config.xdg.configHome}/spicetify";
  colorIni = "${spicetifyDir}/Themes/Sleek/color.ini";

  # Bundled with spicetify-cli upstream, but not installed by nixpkgs' build.
  extensions = [
    "shuffle+.js" # a real shuffle
    "fullAppDisplay.js"
  ];

  sleekCss = pkgs.fetchurl {
    url = "https://raw.githubusercontent.com/spicetify/spicetify-themes/176fdc7b334c3579475edc3f17452bf87f53d51b/Sleek/user.css";
    sha256 = "1iwyk7kmvggwxknqdym9n5w14l9cljkgjldf263c7pnrz7062sdp";
  };

  # Apply theme/extensions to Spotify (-n: don't restart it; it picks up
  # the change on its next reload). A Spotify update restores its stock files,
  # which plain `apply` refuses; then take a fresh backup and apply.
  refresh = pkgs.writeShellApplication {
    name = "spicetify-refresh";
    runtimeInputs = [ pkgs.spicetify-cli ];
    text = ''
      # Not installed yet, never started, or no Dux colors rendered yet.
      [ -d "${spotifyPath}" ] && [ -f "${prefsPath}" ] && [ -f "${colorIni}" ] || exit 0
      spicetify -q apply -n || spicetify -q backup apply -n
    '';
  };
in
{
  imports = [ inputs.nix-flatpak.homeManagerModules.nix-flatpak ];

  # Per-user install (this module's default), so spicetify can write to it.
  services.flatpak.packages = [ spotifyId ];

  home.packages = [
    pkgs.spicetify-cli
    refresh
  ];

  xdg.configFile = {
    # Dux runs these user templates on every theme change.
    "matugen/config.toml".source = (pkgs.formats.toml { }).generate "matugen-config.toml" {
      config = { };
      templates.spicetify = {
        input_path = "${./spicetify-matugen.ini}";
        output_path = colorIni;
        post_hook = lib.getExe refresh;
      };
    };

    # Read-only theme/extension files; color.ini is written by matugen.
    "spicetify/Themes/Sleek/user.css".source = sleekCss;
  }
  // lib.genAttrs' extensions (
    e:
    lib.nameValuePair "spicetify/Extensions/${e}" {
      source = "${pkgs.spicetify-cli.src}/Extensions/${e}";
    }
  );

  # spicetify keeps its own state in config-xpui.ini, so it stays writable:
  # set our keys on every switch (extensions are only added here; remove one
  # with `spicetify config extensions name.js-`), then re-apply.
  home.activation.spicetify = lib.hm.dag.entryAfter [ "writeBoundary" ] ''
    run ${lib.getExe pkgs.spicetify-cli} -q config \
      spotify_path "${spotifyPath}" \
      prefs_path "${prefsPath}" \
      current_theme Sleek \
      color_scheme matugen \
      ${lib.concatMapStringsSep " " (e: "extensions ${lib.escapeShellArg e}") extensions}
    run ${lib.getExe refresh} || true
  '';
}
