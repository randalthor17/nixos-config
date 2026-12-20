{
  config,
  inputs,
  lib,
  pkgs,
  ...
}:

# Dux Shell plugins, from flake inputs named dux-plugin-* (flake.nix),
# installed as system plugins in /etc/xdg/quickshell/dms-plugins. Dux treats
# those as externally managed: no git update check ("repository does not
# exist" for store copies in ~/.config/dms/plugins), no Update/Uninstall.
# Updates: daily via .github/workflows/bump-dux-plugins.yml, or
# `update-plugins` (just these) / Nix Monitor's Rebuild (everything).
# Enabling them and their settings stay in Dux (Settings -> Plugins;
# ~/.config/dms/plugin_settings.json).
# To add one: a flake input named dux-plugin-* (flake = false) + an entry
# below, keyed by the plugin's id from its plugin.json.
let
  plugins = {
    dankKDEConnect = "${inputs.dux-plugin-official}/DankKDEConnect";
    deviceBatteries = inputs.dux-plugin-device-batteries;
    emojiLauncher = inputs.dux-plugin-emoji-launcher;
    fcitx5Indicator = inputs.dux-plugin-fcitx5-indicator;
    quickCapture = "${inputs.dux-plugin-hthienloc}/quickCapture";
    wallarchyDms = inputs.dux-plugin-wallarchy;
    wallwidgy = inputs.dux-plugin-wallwidgy; # wallwidgy.com browser (own plugin); WebP via qtimageformats
    # Reads its config from a hardcoded ~/.config/DankMaterialShell path,
    # which Dux links to its own dir, so the config folder would sit among the
    # plugins. Point it at /etc/dms/nix-monitor.json (below) instead.
    nixMonitor = pkgs.runCommand "dux-plugin-nix-monitor" { } ''
      cp -r ${inputs.dux-plugin-nix-monitor} $out
      chmod -R u+w $out
      substituteInPlace $out/NixMonitor.qml \
        --replace-fail 'Quickshell.env("HOME") + "/.config/DankMaterialShell/plugins/NixMonitor/config.json"' '"/etc/dms/nix-monitor.json"'
    '';
  };
in
{
  environment.etc =
    lib.mapAttrs' (
      id: src: lib.nameValuePair "xdg/quickshell/dms-plugins/${id}" { source = src; }
    ) plugins
    // {
      # Nix Monitor (github:antonjah/nix-monitor): NixOS updates in Dux, whose
      # own updater has no Nix backend. Bar widget comparing the running nixpkgs
      # with nixos-unstable's head, with buttons for:
      #   Rebuild = update all flake inputs + switch (flake.lock left to commit)
      #   GC      = nh clean, keeping 3 days like nix.gc (nix.nix)
      # Both elevate through pkexec, so Dux's polkit agent asks for the password.
      "dms/nix-monitor.json".text = builtins.toJSON {
        rebuildCommand = [
          "bash"
          "-c"
          "cd ${config.programs.nh.flake} && nh os switch --update -e pkexec 2>&1"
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
        updateInterval = 1800;
        nixpkgsChannel = "nixos-unstable";
      };
    };

  # Device Batteries runs its helper with `python3` from PATH: dbus-python
  # (BlueFerry, AirPods), pyudev (instant updates), PyGObject (change signals).
  environment.systemPackages = [
    (pkgs.python3.withPackages (ps: [
      ps.dbus-python
      ps.pyudev
      ps.pygobject3
    ]))
  ];
}
