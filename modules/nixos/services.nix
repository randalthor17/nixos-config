{ lib, pkgs, ... }:

let
  vestaRepo = pkgs.callPackage ../../pkgs/vesta-flatpak/repo.nix { };
in
{
  networking.networkmanager.enable = true;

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

      # VESTA crystal viewer, from the local repo built out of
      # pkgs/vesta-flatpak/*.yml. (A .flatpak bundle can't be used: bundles
      # drop the extra-data info.) The repo only holds a wrapper; VESTA itself
      # is downloaded from jp-minerals.org on install (hash-pinned in the
      # manifest) and must not be committed here, the repo is public.
      # To update: rebuild with flatpak-builder --repo=pkgs/vesta-flatpak/repo.
      {
        appId = "org.jp_minerals.VESTA";
        origin = "vesta-local";
      }
    ]
    # Apps only shipped as .flatpak files on GitHub releases (ATK Control,
    # ArtCraft), pinned in pkgs/flatpak-bundles.json. A GitHub Actions job
    # (.github/workflows/bump-flatpaks.yml) bumps them daily, or run
    # pkgs/bump-flatpak-bundles.sh. A new sha256 makes nix-flatpak reinstall the
    # app on rebuild (data in ~/.var/app is kept). To add one: an entry with
    # repo + asset suffix, then run the script.
    # ATK Control's hidraw access: udev rules in hosts/nixos/default.nix.
    ++ lib.mapAttrsToList (appId: b: {
      inherit appId;
      inherit (b) sha256;
      bundle = "${pkgs.fetchurl { inherit (b) url sha256; }}";
    }) (lib.importJSON ../../pkgs/flatpak-bundles.json);
    # Flathub apps + every runtime (incl. the bundles' runtimes): weekly, and on
    # each rebuild. Bundles: pkgs/flatpak-bundles.json. VESTA: see above.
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
        name = "vesta-local";
        location = "file://${vestaRepo}";
        args = "--no-gpg-verify";
      }
    ];

    # Theming for flatpak apps: home/theming.nix (user-level global override).
  };

  # Keep exactly one VESTA remote (vesta-local), on every activation:
  # - installing a .flatpak bundle (even by hand) creates a hidden
  #   vesta<N>-origin remote each time, and they pile up. Delete them.
  # - nix-flatpak only adds a remote if the name is missing, so after the repo
  #   is rebuilt (new store path) vesta-local would keep the stale URL. Re-point it.
  systemd.services.flatpak-managed-install = {
    path = [
      pkgs.flatpak
      pkgs.gnugrep
      pkgs.gnused
    ];
    preStart = ''
      for n in $(grep -oE '^\[remote "vesta[0-9]*-origin"\]' /var/lib/flatpak/repo/config 2>/dev/null | sed -E 's/.*"(.*)".*/\1/'); do
        flatpak remote-delete --system --force "$n" || true
      done
      if grep -q '^\[remote "vesta-local"\]' /var/lib/flatpak/repo/config 2>/dev/null; then
        flatpak remote-modify --system --url=file://${vestaRepo} vesta-local || true
      fi
    '';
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
