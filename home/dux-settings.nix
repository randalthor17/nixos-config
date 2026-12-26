{
  config,
  lib,
  osConfig,
  pkgs,
  ...
}:

# Dux Shell settings owned here. Dux's JSON files in ~/.config/dms are its own, writable files (the Settings
# UI rewrites them), so they can't be store symlinks: on each activation only the keys below are merged into
# them with jq (objects merged recursively, everything else in the file left as Dux wrote it). Changing one of
# these in the UI lasts until the next switch.
let
  laptop = osConfig.networking.hostName == "x1";

  files = lib.filterAttrs (_: v: v != { }) {
    "settings.json" = lib.optionalAttrs osConfig.services.fprintd.enable {
      # Fingerprint on the lock screen and the greeter (the lock screen's PAM file, which Dux generates in
      # ~/.local/state/dms/pam, has no fprintd; Dux runs fingerprint auth itself when this is on).
      enableFprint = true;
      greeterEnableFprint = true;
    };
    # Plugins are installed for every host (modules/nixos/dux-plugins.nix); these are enabled on the laptop.
    "plugin_settings.json" = lib.optionalAttrs laptop {
      wallwidgy = {
        enabled = true;
        type = "desktop";
      };
      nixMonitor.enabled = true;
    };
  };

  merge =
    name: keys:
    let
      file = "${config.xdg.configHome}/dms/${name}";
      patch = pkgs.writeText "dux-${name}" (builtins.toJSON keys);
    in
    ''
      [ -s "${file}" ] || run sh -c 'echo "{}" > "${file}"'
      tmp=$(mktemp "${file}.XXXXXX")
      if ${lib.getExe pkgs.jq} -s '.[0] * .[1]' "${file}" ${patch} > "$tmp"; then
        # cp into the existing file: keeps its mode and inode (Dux watches the file)
        cmp -s "$tmp" "${file}" || run cp "$tmp" "${file}"
      else
        warnEcho "dux-settings: ${file} is not valid JSON, left unchanged"
      fi
      rm -f "$tmp"
    '';
in
{
  home.activation.duxSettings = lib.mkIf (files != { }) (
    config.lib.dag.entryAfter [ "writeBoundary" ] ''
      run mkdir -p "${config.xdg.configHome}/dms"
      ${lib.concatStrings (lib.mapAttrsToList merge files)}
    ''
  );
}
