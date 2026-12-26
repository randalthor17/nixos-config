{ inputs, lib, ... }:

{
  # An Android phone or tablet as a second monitor (github:randalthor17/pdisp): the evdi kernel module with one
  # virtual display, the udev rule for USB, the pdispd user service (USB and Wi-Fi), the pdisp-gui tray app, and
  # the firewall port for Wi-Fi. The touch/pen mapping for niri is in home/niri.nix.
  imports = [ inputs.pdisp.nixosModules.default ];

  services.pdisp = {
    enable = true;
    openFirewall = true; # TCP+UDP 47110 for Wi-Fi, and UDP 5353 so the app finds this PC (mDNS); a USB cable needs no port
    evdiDevices = 1;
  };

  # Neither starts with the session: launch the tray app by hand (pdisp gui) and start the daemon from it,
  # or with `systemctl --user start pdispd`.
  systemd.user.services.pdisp-gui.wantedBy = lib.mkForce [ ];
  systemd.user.services.pdispd.wantedBy = lib.mkForce [ ];
}
