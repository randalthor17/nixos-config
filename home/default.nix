{ ... }:

{
  # Home-manager entry point for rand. The desktop shell (Dux Shell) is
  # system-wide (modules/nixos/desktop.nix).
  imports = [
    ./shell.nix
    ./theming.nix
    ./input.nix
    ./niri.nix
    ./apps.nix
    # ./zen.nix # disabled for now, see flake.nix
    ./helium.nix
    ./spicetify.nix
    ./kdeconnect.nix
    ./dev.nix
    ./neovim.nix
    ./zed.nix
    ./matlab
    ./discord-phoenix.nix
  ];

  home.username = "rand";
  home.homeDirectory = "/home/rand";
  home.stateVersion = "26.05"; # match system.stateVersion
}
