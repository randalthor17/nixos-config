{
  lib,
  osConfig,
  inputs,
  pkgs,
  ...
}:

{
  # Touch and pen of the pdisp monitor go to that monitor only (adds input.touch and input.tablet below).
  # Desktop only: pdisp itself (modules/nixos/pdisp.nix) is imported by hosts/nixos alone.
  imports = [ inputs.pdisp.homeManagerModules.default ];
  programs.pdisp.niri.enable = osConfig.networking.hostName == "nixos";

  # niri itself is installed system-wide (modules/nixos/desktop.nix), so this module
  # only owns the config: no session units or portal config from home-manager.
  # `package` stays at its default so the generated config is validated at
  # build time (checkConfig runs `niri validate`).
  wayland.windowManager.niri = {
    enable = true;
    systemd.enable = false;
    portalPackage = null;

    # Dux Shell writes these into ~/.config/niri/dms/. Included after `settings`
    # so Dux wins. layout.kdl = Settings > System & integrations > niri (gaps,
    # borders, corner radius); animations.kdl = the animation settings (its "First
    # Time Setup" banner). These includes replace the "add include" buttons, which
    # can't edit the read-only config.kdl. input/binds/outputs/cursor
    # stay skipped (managed here), except input/outputs on the laptop (below).
    extraConfig = ''
      include optional=true "dms/layout.kdl"
      include optional=true "dms/colors.kdl"
      include optional=true "dms/alttab.kdl"
      include optional=true "dms/windowrules.kdl"
      include optional=true "dms/wpblur.kdl"
      include optional=true "dms/animations.kdl"
    ''
    # Laptop: touchpad/mouse and display (scale) from Dux's Settings UI too. On the desktop these stay
    # managed here (settings.input, settings.output).
    + lib.optionalString (osConfig.networking.hostName == "x1") ''
      include optional=true "dms/input.kdl"
      include optional=true "dms/outputs.kdl"
    '';

    # settings -> KDL conventions (home-manager's toKDL):
    #   {}        -> flag node (no arguments)
    #   _props    -> key=value properties on the node
    #   _args     -> positional arguments on a parameterized node
    #   _children -> ordered list, needed for repeated node names
    settings = {
      prefer-no-csd = { };

      # Cursor from the central theme (hosts/nixos/theme.nix)
      cursor = {
        xcursor-theme = osConfig.theme.cursor.name;
        xcursor-size = osConfig.theme.cursor.size;
      };

      hotkey-overlay.skip-at-startup = { };

      # The desktop's monitor. On the laptop Dux's display settings own the outputs (dms/outputs.kdl).
      output = lib.mkIf (osConfig.networking.hostName == "nixos") {
        _args = [ "DP-1" ];
        mode = "1920x1080@99.999";
        # VRR only while a window with the variable-refresh-rate rule is on
        # screen (see the window rules below), not for the whole desktop.
        variable-refresh-rate._props.on-demand = true;
      };

      # blur = {
      #   passes = 2;
      #   offset = 3.0;
      #   noise = 0.03;
      #   saturation = 1.0;
      # };

      input = {
        keyboard.xkb.layout = "us";
        # Focus the window under the cursor. max-scroll-amount 0%: hovering a
        # partly off-screen column focuses it without scrolling the view to it.
        focus-follows-mouse._props.max-scroll-amount = "0%";
        touchpad = {
          tap = { };
          natural-scroll = { };
        };
      };

      layout = {
        gaps = 20;
        default-column-width.proportion = 0.5;
        preset-column-widths._children = [
          { proportion = 0.33333; }
          { proportion = 0.5; }
          { proportion = 0.66667; }
        ];
        focus-ring.width = 2;
      };

      # Lets shell notification actions focus windows
      debug.honor-xdg-activation-with-invalid-serial = { };

      binds = {
        # Dux Shell (dms ipc)
        "Mod+Space".spawn-sh = "dms ipc call spotlight toggle";
        "Mod+S".spawn-sh = "dms ipc call control-center toggle";
        "Mod+Comma".spawn-sh = "dms ipc call settings focusOrToggle";
        "Mod+Ctrl+N".spawn-sh = "dms ipc call notifications toggle";
        "Mod+Alt+L".spawn-sh = "dms ipc call lock lock";
        "Mod+Shift+Slash".spawn-sh = "dms ipc call keybinds toggle niri";
        "XF86AudioRaiseVolume".spawn-sh = "dms ipc call audio increment 3";
        "XF86AudioLowerVolume".spawn-sh = "dms ipc call audio decrement 3";
        "XF86AudioMute".spawn-sh = "dms ipc call audio mute";
        "XF86MonBrightnessUp".spawn-sh = "dms ipc call brightness increment 5 \"\"";
        "XF86MonBrightnessDown".spawn-sh = "dms ipc call brightness decrement 5 \"\"";

        # Apps
        "Mod+Return".spawn = "kitty";
        # Whatever the default browser is (mimeapps.list, set in home/helium.nix)
        "Mod+B".spawn-sh =
          ''${pkgs.gtk3}/bin/gtk-launch "$(${pkgs.xdg-utils}/bin/xdg-mime query default x-scheme-handler/https)"'';
        "Mod+E".spawn = [
          "dfiles"
          "open"
        ];

        # Windows
        "Mod+Q".close-window = { };
        "Mod+F".maximize-column = { };
        "Mod+Shift+F".fullscreen-window = { };
        "Mod+V".toggle-window-floating = { };
        "Mod+R".switch-preset-column-width = { };
        "Mod+Minus".set-column-width = "-10%";
        "Mod+Equal".set-column-width = "+10%";

        # Focus / move
        "Mod+H".focus-column-left = { };
        "Mod+L".focus-column-right = { };
        "Mod+J".focus-window-down = { };
        "Mod+K".focus-window-up = { };
        "Mod+Ctrl+H".move-column-left = { };
        "Mod+Ctrl+L".move-column-right = { };
        "Mod+Ctrl+J".move-window-down = { };
        "Mod+Ctrl+K".move-window-up = { };

        # Workspaces
        "Mod+O".toggle-overview = { };
        "Mod+1".focus-workspace = 1;
        "Mod+2".focus-workspace = 2;
        "Mod+3".focus-workspace = 3;
        "Mod+4".focus-workspace = 4;
        "Mod+5".focus-workspace = 5;
        "Mod+Shift+1".move-column-to-workspace = 1;
        "Mod+Shift+2".move-column-to-workspace = 2;
        "Mod+Shift+3".move-column-to-workspace = 3;
        "Mod+Shift+4".move-column-to-workspace = 4;
        "Mod+Shift+5".move-column-to-workspace = 5;

        # Screenshots
        "Print".screenshot = { };
        "Mod+Shift+S".screenshot = { };
        "Ctrl+Print".screenshot-screen = { };
        "Alt+Print".screenshot-window = { };

        "Mod+Shift+E".quit = { };
      };

      # Window rules repeat the same node name, so they go in _children.
      _children = [
        # Rounded corners everywhere
        {
          window-rule = {
            geometry-corner-radius = 20;
            clip-to-geometry = true;
          };
        }
        # VRR (on-demand, see output): video plays at its own frame rate.
        {
          window-rule = {
            match._props.app-id = "^mpv$";
            variable-refresh-rate = true;
          };
        }
        # VRR for YouTube in Helium (window title "<tab> - YouTube - Helium"), while
        # that tab is the active one, fullscreen or not. Once niri is newer than
        # 26.04, replace with `variable-refresh-rate = "fullscreen-only";` on an
        # app-id match (niri 83193223: on-demand VRR only while fullscreen).
        {
          window-rule = {
            match._props = {
              app-id = "^helium$";
              title = " - YouTube - Helium$";
            };
            variable-refresh-rate = true;
          };
        }
        # Allow Niri to blur behind transparent Kitty windows
        # {
        #   window-rule = {
        #     match._props.app-id = "^kitty$";
        #     background-effect = {
        #       blur = true;
        #       xray = false;
        #     };
        #   };
        # }
      ];
    };
  };
}
