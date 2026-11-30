{ ... }:

{
  imports = [
    ./nix.nix
    ./boot.nix
    ./hardware.nix
    ./services.nix
    ./pdisp.nix
    ./desktop.nix
    ./fonts.nix
    ./theme.nix
    ./users.nix
    ./virtualization.nix
  ];
}
