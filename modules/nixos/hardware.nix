{ pkgs, inputs, ... }:

{
  imports = [
    inputs.hid-hwre.nixosModules.default
  ];

  hardware.graphics.enable = true;
  hardware.bluetooth.enable = true;

  # i2c (+ ddcutil) for monitor brightness over DDC/CI
  hardware.i2c.enable = true;
  environment.systemPackages = [ pkgs.ddcutil ];

  # Compressed swap in RAM (zstd; performance.nix raises it to 100% of RAM)
  zramSwap.enable = true;

  # ---- Audio -------------------------------------------------------------
  security.rtkit.enable = true;
  services.pipewire = {
    enable = true;
    alsa.enable = true;
    pulse.enable = true;
  };

  # ---- Power -------------------------------------------------------------
  # Power profiles: power-profiles-daemon on the desktop (hosts/nixos/hardware.nix), TLP on the laptop (hosts/x1).
  services.upower.enable = true;

  # MK75 keyboard + ATK VXE R1 NK mouse: battery in UPower, keyboard backlight.
  hardware.hid-hwre.enable = true;

  # services.hardware.openrgb.enable = true;
  # hardware.fancontrol.enable = true; # coolercontrol
}
