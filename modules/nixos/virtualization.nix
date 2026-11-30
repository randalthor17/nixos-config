{ ... }:

{
  programs.virt-manager.enable = true;
  users.groups.libvirtd.members = [ "rand" ];
  virtualisation.libvirtd.enable = true;
  virtualisation.spiceUSBRedirection.enable = true;
}
