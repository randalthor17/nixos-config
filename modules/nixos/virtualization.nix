{ lib, ... }:

{
  programs.virt-manager.enable = true;
  users.groups.libvirtd.members = [ "rand" ];
  virtualisation.libvirtd.enable = true;
  # Start libvirtd on first use (libvirtd.socket, e.g. virt-manager connecting), not at boot.
  systemd.services.libvirtd.wantedBy = lib.mkForce [ ];
  virtualisation.spiceUSBRedirection.enable = true;
}
