{ lib, pkgs, ... }:

{
  networking.networkmanager.enable = true;
  # Nothing waits for the network at boot, so don't block on it.
  systemd.services.NetworkManager-wait-online.enable = false;
  networking.modemmanager.enable = false; # no WWAN modem

  # NetworkManager "shared" connections (hotspot / internet sharing) run their own dnsmasq, but the NixOS firewall drops
  # DHCP and DNS from the clients. Fedora's firewalld has an "nm-shared" zone for this; here a dispatcher script opens
  # UDP 67/53 and TCP 53 on the interface only while a shared connection is up on it. A firewall reload drops the rules
  # until the connection is brought up again.
  networking.networkmanager.dispatcherScripts = [
    {
      type = "basic";
      source = pkgs.writeShellScript "nm-shared-firewall" ''
        iface="$1"; action="$2"
        [ "$action" = up ] || [ "$action" = down ] || exit 0
        method=$(${pkgs.networkmanager}/bin/nmcli -g ipv4.method connection show uuid "$CONNECTION_UUID" 2>/dev/null)
        [ "$method" = shared ] || exit 0
        ipt=${pkgs.iptables}/bin/iptables
        for rule in "udp --dport 67" "udp --dport 53" "tcp --dport 53"; do
          if [ "$action" = up ]; then
            $ipt -C nixos-fw -i "$iface" -p $rule -j ACCEPT 2>/dev/null || $ipt -I nixos-fw 1 -i "$iface" -p $rule -j ACCEPT
          else
            $ipt -D nixos-fw -i "$iface" -p $rule -j ACCEPT 2>/dev/null || true
          fi
        done
      '';
    }
  ];

  services.flatpak = {
    enable = true;
    packages = [
      "org.qbittorrent.qBittorrent"

      # VESTA crystal viewer, from the flats remote (github.com/randalthor17/flats builds and publishes it in CI; a .flatpak
      # bundle can't be used: bundles drop the extra-data info). The package only holds a wrapper; VESTA itself is downloaded
      # from jp-minerals.org on install (hash-pinned in the manifest) and must not be committed anywhere public.
      {
        appId = "org.jp_minerals.VESTA";
        origin = "flats";
      }
    ]
    # Apps only shipped as .flatpak files on GitHub releases (ATK Control,
    # ArtCraft), pinned in pkgs/flatpak-bundles.json. A GitHub Actions job
    # (.github/workflows/bump-flatpaks.yml) bumps them daily, or run
    # pkgs/bump-flatpak-bundles.sh. A new sha256 makes nix-flatpak reinstall the
    # app on rebuild (data in ~/.var/app is kept). To add one: an entry with
    # repo + asset suffix, then run the script. "install": false keeps an entry
    # tracked and bumped without installing it.
    # ATK Control's hidraw access: udev rules in hosts/nixos/default.nix.
    ++ lib.mapAttrsToList (appId: b: {
      inherit appId;
      inherit (b) sha256;
      bundle = "${pkgs.fetchurl { inherit (b) url sha256; }}";
    }) (lib.filterAttrs (_: b: b.install or true) (lib.importJSON ../../pkgs/flatpak-bundles.json));
    # Flathub apps + every runtime (incl. the bundles' runtimes): weekly, and on
    # each rebuild. Bundles: pkgs/flatpak-bundles.json. VESTA: flats remote above.
    update.auto = {
      enable = true;
      onCalendar = "weekly";
    };
    remotes = [
      {
        name = "flathub";
        location = "https://dl.flathub.org/repo/flathub.flatpakrepo";
      }
      {
        # Built from source by CI: the Qt style extension (user-level, home/theming.nix) and VESTA. Unsigned, HTTPS only.
        name = "flats";
        location = "https://randalthor17.github.io/flats/flats.flatpakrepo";
      }
    ];

    # Theming for flatpak apps: home/theming.nix (user-level global override).
  };

  # winboat runs Windows in a container; it needs a runtime (and KVM).
  virtualisation.podman = {
    enable = true;
    defaultNetwork.settings.dns_enabled = true; # compose networks resolve container names
  };
  programs.kdeconnect.enable = true;

  # Mounting drives in file managers
  services.udisks2.enable = true;
  services.gvfs.enable = true;
}
