{ ... }:

{
  users.users."rand" = {
    isNormalUser = true;
    description = "S. M. A Kahar Auhon";
    extraGroups = [
      "wheel"
      "networkmanager"
      "video"
      "audio"
      "input"
      "storage"
      "i2c"
      "uinput" # KDE Connect drawing tablet: virtual pen device via /dev/uinput
    ];
  };
}
