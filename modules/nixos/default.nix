{ ... }:

{
  imports = [
    ./nix.nix
    ./boot.nix
    ./hardware.nix
    ./services.nix
    ./pdisp.nix
    ./desktop.nix
    ./dux-plugins.nix
    ./fonts.nix
    ./theme.nix
    ./users.nix
    ./virtualization.nix
    ./waydroid.nix
    ./nix-ld.nix
    ./performance.nix
  ];
}
