{ pkgs, inputs, ... }:

{
  imports = [
    inputs.hid-hwre.nixosModules.default
    inputs.hid-hwre.nixosModules.valuetop-display
  ];

  hardware.graphics.enable = true;
  hardware.bluetooth.enable = true;

  # i2c (+ ddcutil) for monitor brightness over DDC/CI
  hardware.i2c.enable = true;
  environment.systemPackages = [ pkgs.ddcutil ];

  # Compressed swap in RAM (zstd, up to 50% of RAM by default)
  zramSwap.enable = true;

  # hoco "CSR" dongle (0a12:0001, really a Barrot clone). Cold at boot it comes
  # up half-initialised (HCI ver=9 rev=0001), never answers Read Buffer Size
  # (`Opcode 0x1005 failed: -110`) and bluetooth power-on stalls. One USB reset
  # after btusb's first attempt makes it come up as its real self (ver=10).
  services.udev.extraRules = ''
    ACTION=="add", SUBSYSTEM=="usb", ATTR{idVendor}=="0a12", ATTR{idProduct}=="0001", \
      TAG+="systemd", ENV{SYSTEMD_WANTS}+="hoco-bt-reset.service"
  '';
  systemd.services.hoco-bt-reset = {
    description = "Reset hoco fake-CSR Bluetooth dongle once after btusb probe";
    serviceConfig = {
      Type = "oneshot";
      # let btusb probe and time out first (~5s after USB enumeration at boot)
      ExecStartPre = "${pkgs.coreutils}/bin/sleep 10";
      ExecStart = "${pkgs.usbutils}/bin/usbreset 0a12:0001";
    };
  };

  # ---- Audio -------------------------------------------------------------
  security.rtkit.enable = true;
  services.pipewire = {
    enable = true;
    alsa.enable = true;
    pulse.enable = true;
  };

  # ---- Power -------------------------------------------------------------
  services.power-profiles-daemon.enable = true;
  services.upower.enable = true;

  # MK75 keyboard + ATK VXE R1 NK mouse: battery in UPower, keyboard backlight.
  hardware.hid-hwre.enable = true;

  # ValueTop Tempest DF6 case display (CPU/GPU temp + cooler RPM). Also loads
  # the kernel's it87 for the IT8689E fan tachometer. Desktop only: leave this
  # module out of a laptop's imports so it is never built or loaded there.
  hardware.valuetop-display.enable = true;

  # The USB mouse dongle (wake-enabled) fires a PME wake if suspend starts while
  # input is still settling, so the PC wakes immediately. Delay entering S3
  # briefly; mouse wake itself stays enabled.
  systemd.services.systemd-suspend.serviceConfig.ExecStartPre = "${pkgs.coreutils}/bin/sleep 3";

  # services.hardware.openrgb.enable = true;
  # hardware.fancontrol.enable = true; # coolercontrol
}
