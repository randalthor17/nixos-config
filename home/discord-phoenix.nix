{ config, pkgs, ... }:

# Discord Phoenix + Sunbird live in ~/.local/opt/discord-phoenix and
# ~/.local/share/discord-phoenix/sunbird, installed and self-updated by Sunbird's own installer
# (like MATLAB: the vendor owns the install, the config only provides tooling).
# Pinning the build here would fight Sunbird, which picks the build it supports.
# The binary runs through nix-ld (modules/nixos/nix-ld.nix), no extra libraries.
#
# `discord-phoenix-install` installs or switches builds (arrows + Enter); extra
# args go to the installer, e.g. --uninstall, --no-sunbird, --channel prerelease.
{
  # Dux colors as a Sunbird theme, re-rendered on every Dux theme change (a user
  # template, like Spicetify's). Pick "dux" in Sunbird's desktop-themes plugin
  # settings once (reload plugins first so it lists the file).
  matugen.templates.sunbird = {
    input_path = "${./sunbird-matugen.css}";
    output_path = "${config.xdg.dataHome}/discord-phoenix/sunbird/themes/dux.theme.css";
  };

  home.packages = [
    (pkgs.writeShellApplication {
      name = "discord-phoenix-install";
      runtimeInputs = with pkgs; [
        curl
        gnutar
        brotli # unpacks Discord's package
      ];
      text = ''
        curl -fsSL https://assets.sunbird.tools/plugins/install-discord.sh | sh -s -- "$@"
      '';
    })
  ];
}
