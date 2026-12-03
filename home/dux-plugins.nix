{ inputs, pkgs, ... }:

# Dux Shell plugins, from flake inputs (flake.nix), linked read-only into
# ~/.config/dms/plugins. Updates: daily via .github/workflows/bump-dux-plugins.yml,
# or `update-plugins` (just these) / Nix Monitor's Rebuild (everything); not
# `dms plugins update`. Enabling them and their settings stay in Dux
# (Settings -> Plugins; ~/.config/dms/plugin_settings.json).
# To add one: a flake input named dux-plugin-* (flake = false) + an entry below,
# keyed by the plugin's id from its plugin.json.
let
  flake = "/home/rand/nixos-config";

  plugins = {
    dankKDEConnect = "${inputs.dux-plugin-official}/DankKDEConnect";
    deviceBatteries = inputs.dux-plugin-device-batteries;
    emojiLauncher = inputs.dux-plugin-emoji-launcher;
    fcitx5Indicator = inputs.dux-plugin-fcitx5-indicator;
    quickCapture = "${inputs.dux-plugin-hthienloc}/quickCapture";
    wallarchyDms = inputs.dux-plugin-wallarchy;
    # Reads its config from a hardcoded DankMaterialShell path, which Dux links
    # to its own dir: the config folder would land among the plugins and Dux
    # tries to load it. Point it at ~/.config/dms/nix-monitor.json instead.
    nixMonitor = pkgs.runCommand "dux-plugin-nix-monitor" { } ''
      cp -r ${inputs.dux-plugin-nix-monitor} $out
      chmod -R u+w $out
      substituteInPlace $out/NixMonitor.qml \
        --replace-fail "/.config/DankMaterialShell/plugins/NixMonitor/config.json" "/.config/dms/nix-monitor.json"
    '';
  };
in
{
  # Device Batteries runs its helper with `python3` from PATH: dbus-python
  # (BlueFerry, AirPods), pyudev (instant updates), PyGObject (change signals).
  home.packages = [
    (pkgs.python3.withPackages (ps: [
      ps.dbus-python
      ps.pyudev
      ps.pygobject3
    ]))
  ];

  home.file =
    builtins.listToAttrs (
      map (id: {
        name = ".config/dms/plugins/${id}";
        value.source = plugins.${id};
      }) (builtins.attrNames plugins)
    )
    # Nix Monitor (github:antonjah/nix-monitor): NixOS updates in Dux, whose own
    # updater has no Nix backend. Bar widget comparing the running nixpkgs with
    # nixos-unstable's head, with buttons for:
    #   Rebuild = update all flake inputs + switch (flake.lock left to commit)
    #   GC      = nh clean, keeping 3 days like nix.gc in modules/nixos/nix.nix
    # Both elevate through pkexec, so Dux's polkit agent asks for the password.
    # Config path patched above.
    // {
      ".config/dms/nix-monitor.json".text = builtins.toJSON {
        rebuildCommand = [
          "bash"
          "-c"
          "cd ${flake} && nh os switch --update -e pkexec 2>&1"
        ];
        gcCommand = [
          "bash"
          "-c"
          "nh clean all --keep-since 3d -e pkexec 2>&1"
        ];
        generationsCommand = [
          "sh"
          "-c"
          "ls -d /nix/var/nix/profiles/system-*-link | wc -l"
        ];
        # du over the whole store is slow; low I/O priority and a longer interval
        storeSizeCommand = [
          "sh"
          "-c"
          "ionice -c3 du -sh /nix/store 2>/dev/null | cut -f1"
        ];
        updateInterval = 900;
        nixpkgsChannel = "nixos-unstable";
      };
    };
}
