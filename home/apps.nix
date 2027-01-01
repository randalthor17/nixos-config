{
  lib,
  osConfig,
  pkgs,
  ...
}:

let
  desktop = osConfig.networking.hostName == "nixos"; # not on the laptop (hosts/x1)
in
{
  programs.kitty = {
    enable = true;
    settings = {
      hide_window_decorations = "yes";
    };
    # Dux Shell writes dank-theme.conf and dank-tabs.conf here.
    extraConfig = "globinclude dank-*.conf";
  };

  # Firefox replaced by Helium (home/helium.nix); Zen (home/zen.nix) is
  # disabled for now (see flake.nix).
  # programs.firefox = {
  #   enable = true;
  #   # Pywalfox: native host + extension (Dux Shell themes Firefox through it).
  #   nativeMessagingHosts = [ pkgs.pywalfox-native ];
  #   policies.ExtensionSettings."pywalfox@frewacom.org" = {
  #     install_url = "https://addons.mozilla.org/firefox/downloads/latest/pywalfox/latest.xpi";
  #     installation_mode = "normal_installed";
  #   };
  # };

  programs.zathura.enable = true; # PDFs
  programs.mpv.enable = true;
  programs.yt-dlp.enable = true;

  home.packages =
    with pkgs;
    [
      # Dux Shell calls `pywalfox` from PATH to theme Firefox (unused while Helium is the default)
      # pywalfox-native

      # Files / viewers / media
      loupe # images
      pavucontrol

      # CLI / network
      ani-cli
      copyparty
      rclone
    ]
    ++ lib.optionals desktop [
      # Windows apps in a container (needs podman, see modules/nixos/services.nix)
      winboat

      # AMD GPU monitor
      amdgpu_top
    ];
}
