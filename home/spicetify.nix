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

  # Extension file -> source. Linked into Extensions/ and enabled.
  extensions = {
    # Bundled with spicetify-cli upstream, but not installed by nixpkgs' build.
    "shuffle+.js" = "${pkgs.spicetify-cli.src}/Extensions/shuffle+.js"; # a real shuffle
    "fullAppDisplay.js" = "${pkgs.spicetify-cli.src}/Extensions/fullAppDisplay.js";
    # adblockify (rxri/spicetify-extensions). Against Spotify's terms; can
    # break when Spotify changes how ads are served.
    "adblock.js" = pkgs.fetchurl {
      url = "https://raw.githubusercontent.com/rxri/spicetify-extensions/5da6cf1bb723f9efd0177f5fa4f4673b9e0c0936/adblock/adblock.js";
      sha256 = "1y49x21yjwa9bs28h234y8slf97rkf0cdr4y75bc89q0nwc8p7rj";
    };
  };

  # Custom app dir -> source. Linked into CustomApps/ and enabled.
  customApps = {
    # Marketplace: browse/install community extensions and themes from inside
    # Spotify. What it installs lives in Spotify's own storage, not in Nix.
    marketplace = pkgs.fetchzip {
      url = "https://github.com/spicetify/marketplace/releases/download/v1.0.12/marketplace.zip";
      sha256 = "09ic3rjlcjqc2cvicfniq3i6f1kazw6cpmvs5jzhvz2ii4ms7zj1";
    };
  };

  sleekCss = pkgs.fetchurl {
    url = "https://raw.githubusercontent.com/spicetify/spicetify-themes/176fdc7b334c3579475edc3f17452bf87f53d51b/Sleek/user.css";
    sha256 = "1iwyk7kmvggwxknqdym9n5w14l9cljkgjldf263c7pnrz7062sdp";
  };

  # Apply theme/extensions to Spotify (-n: don't restart it; it picks up
  # the change on its next reload). A Spotify update restores its stock files,
  # which plain `apply` refuses; then take a fresh backup and apply.
  # A full `apply` re-patches Spotify (~10 s); `refresh` only rewrites the theme's
  # colors/CSS (~0.2 s). Dux runs this hook on every theme generation, including
  # each login, so apply only when needed: Spotify is stock (first run, or a
  # Spotify update restored xpui.spa), or the extensions/apps/theme set changed
  # (stamp from Nix below). Otherwise refresh.
  appliedStamp = "${config.xdg.stateHome}/spicetify-applied";
  setup = builtins.hashString "sha256" (
    builtins.toJSON {
      inherit extensions customApps;
      css = sleekCss;
    }
  );
  refresh = pkgs.writeShellApplication {
    name = "spicetify-refresh";
    runtimeInputs = [ pkgs.spicetify-cli ];
    text = ''
      # Not installed yet, never started, or no Dux colors rendered yet.
      [ -d "${spotifyPath}" ] && [ -f "${prefsPath}" ] && [ -f "${colorIni}" ] || exit 0
      if [ -e "${spotifyPath}/Apps/xpui.spa" ]; then
        spicetify -q backup apply -n
      elif [ "$(cat "${appliedStamp}" 2>/dev/null)" != "${setup}" ]; then
        spicetify -q apply -n || spicetify -q backup apply -n
      else
        spicetify -q refresh -n
        exit 0
      fi
      mkdir -p "$(dirname "${appliedStamp}")"
      echo "${setup}" >"${appliedStamp}"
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

  # Dux runs these user templates on every theme change (matugen.templates: assembled into
  # ~/.config/matugen/config.toml by the m3e module, together with the theme templates).
  matugen.templates.spicetify = {
    input_path = "${./spicetify-matugen.ini}";
    output_path = colorIni;
    post_hook = lib.getExe refresh;
  };

  xdg.configFile = {
    # Read-only theme/extension files; color.ini is written by matugen.
    "spicetify/Themes/Sleek/user.css".source = sleekCss;
  }
  // lib.mapAttrs' (
    e: src: lib.nameValuePair "spicetify/Extensions/${e}" { source = src; }
  ) extensions
  // lib.mapAttrs' (
    a: src: lib.nameValuePair "spicetify/CustomApps/${a}" { source = src; }
  ) customApps;

  # spicetify keeps its own state in config-xpui.ini, so it stays writable:
  # set our keys on every switch (extensions/apps are only added here; remove
  # one with `spicetify config extensions name.js-`), then re-apply.
  home.activation.spicetify = lib.hm.dag.entryAfter [ "writeBoundary" ] ''
    run ${lib.getExe pkgs.spicetify-cli} -q config \
      spotify_path "${spotifyPath}" \
      prefs_path "${prefsPath}" \
      current_theme Sleek \
      color_scheme matugen \
      ${
        lib.concatMapStringsSep " " (e: "extensions ${lib.escapeShellArg e}") (lib.attrNames extensions)
      } \
      ${lib.concatMapStringsSep " " (a: "custom_apps ${lib.escapeShellArg a}") (
        lib.attrNames customApps
      )}
    run ${lib.getExe refresh} || true
  '';
}
