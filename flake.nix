{
  description = "NixOS + niri + Dux Shell (home-manager)";

  inputs = {
    nixpkgs.url = "github:nixos/nixpkgs/nixos-unstable";

    home-manager = {
      url = "github:nix-community/home-manager";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    lazyvim.url = "github:pfassina/lazyvim-nix";

    # Secure Boot: signed systemd-boot + kernels/initrds, see modules/nixos/boot.nix.
    lanzaboote = {
      url = "github:nix-community/lanzaboote/v1.2.0";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # Material 3 Expressive themes (GTK 3/4, KDE schemes, Qt style), rendered by Dux's matugen via user templates.
    m3e = {
      url = "github:randalthor17/material-dms-themes";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # Zen browser, disabled for now (Helium is the default; home/helium.nix).
    # To restore: uncomment this and ./zen.nix in home/default.nix, then `nix flake lock`.
    # # Zen browser (not in nixpkgs); home-manager module in home/zen.nix.
    # zen-browser = {
    #   url = "github:0xc000022070/zen-browser-flake";
    #   inputs = {
    #     nixpkgs.follows = "nixpkgs";
    #     home-manager.follows = "home-manager";
    #   };
    # };

    # Helium browser (Chromium-based, not in nixpkgs), see home/helium.nix.
    helium = {
      url = "github:oxcl/nix-flake-helium-browser";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # Dux Shell plugins (system plugins in /etc, see modules/nixos/dux-plugins.nix).
    # Inputs named dux-plugin-* are bumped by .github/workflows/bump-dux-plugins.yml
    # and the `update-plugins` alias (home/shell.nix); keep the prefix.
    dux-plugin-nix-monitor.url = "github:antonjah/nix-monitor";
    dux-plugin-official = {
      url = "github:duxlabs-dev/dux-plugins";
      flake = false;
    };
    dux-plugin-device-batteries = {
      url = "github:joshii-h/dms-device-batteries";
      flake = false;
    };
    dux-plugin-emoji-launcher = {
      url = "github:devnullvoid/dms-emoji-launcher";
      flake = false;
    };
    dux-plugin-fcitx5-indicator = {
      url = "github:Nixie24/dux-plugin-fcitx5-indicator";
      flake = false;
    };
    dux-plugin-hthienloc = {
      url = "github:hthienloc/dms-plugins";
      flake = false;
    };
    dux-plugin-wallarchy = {
      url = "github:alamin147/wallarchyDms";
      flake = false;
    };
    dux-plugin-wallwidgy = {
      url = "github:randalthor17/wallwidgy-dms";
      flake = false;
    };

    # Declarative flatpaks (qBittorrent), see modules/nixos/services.nix.
    nix-flatpak.url = "github:gmodena/nix-flatpak";

    # Battery + keyboard backlight for the MK75 keyboard and ATK VXE R1 NK mouse.
    hid-hwre = {
      url = "github:randalthor17/hw-re-upower-kernel-module";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # pdisp: an Android phone or tablet as a second monitor (daemon, tray app, niri touch mapping),
    # see modules/nixos/pdisp.nix and home/niri.nix. Follows nixpkgs so its Qt is the system's Qt
    # (the qtengine platform theme below loads into it).
    pdisp = {
      url = "github:randalthor17/pdisp";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # Dux packages and their NixOS modules come from here until 2.2 reaches nixos-unstable
    # (modules/nixos/dux.nix). Drop this input and that module then.
    nixpkgs-dux.url = "github:nixos/nixpkgs/nixos-unstable-small";

    # Qt platform theme (KDE color-scheme based), see modules/nixos/theme.nix.
    qtengine = {
      url = "github:kossLAN/qtengine";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # Neovim colorschemes (also what Dux Shell's neovim template targets).
    base46 = {
      url = "github:duxlabs-dev/base46";
      flake = false;
    };
  };

  outputs =
    {
      nixpkgs,
      home-manager,
      nix-flatpak,
      ...
    }@inputs:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      # The attribute name must match networking.hostName (hosts/nixos).
      nixosConfigurations."nixos" = nixpkgs.lib.nixosSystem {
        specialArgs = { inherit inputs; };
        modules = [
          ./hosts/nixos
          home-manager.nixosModules.home-manager
          nix-flatpak.nixosModules.nix-flatpak
          inputs.m3e.nixosModules.default
          {
            home-manager = {
              useGlobalPkgs = true;
              useUserPackages = true;
              extraSpecialArgs = { inherit inputs; };
              sharedModules = [ inputs.m3e.homeManagerModules.default ];
              users."rand" = import ./home;
            };
          }
        ];
      };

      # Project templates: `nix flake init -t ~/nixos-config#c && direnv allow`
      templates.c = {
        path = ./templates/c;
        description = "C/C++ dev shell (make, cmake, meson, autotools, gdb, valgrind, clangd) with direnv";
      };

      # Local AI tooling: `nix develop`.
      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          buildInputs = with pkgs; [
            opencode
            ollama-rocm
            nixfmt
            statix
            deadnix
          ];

          shellHook = ''
            export OLLAMA_CONTEXT_LENGTH=65536
            export HSA_OVERRIDE_GFX_VERSION=11.0.0
          '';
        };
      });
    };
}
