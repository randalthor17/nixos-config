{ inputs, ... }:

{
  # An Android phone or tablet as a second monitor (github:randalthor17/pdisp): the evdi kernel module with one
  # virtual display, the udev rule for USB, the pdispd user service (USB and Wi-Fi), the pdisp-gui tray app, and
  # the firewall port for Wi-Fi. The touch/pen mapping for niri is in home/niri.nix.
  imports = [ inputs.pdisp.nixosModules.default ];

  services.pdisp = {
    enable = true;
    openFirewall = true; # TCP+UDP 47110 for Wi-Fi, and UDP 5353 so the app finds this PC (mDNS); a USB cable needs no port
    evdiDevices = 2; # the second virtual display is for the tests (tests/niri-session.sh), so they never touch the one a tablet is using
  };
}
