{ pkgs, ... }:

# Internal speakers: the Windows Dolby DAX3 tuning for this exact machine, as a PipeWire filter chain.
# Source XML: INTELAUDIO_DEV_0285_SUBSYS_17AA2293_PCI_SUBSYS_229217AA.xml from the Windows driver
# (dax3_ext_rtk), converted with speaker-tuning-to-easyeffects f059e6e:
#   python3 dolby_to_pipewire.py <xml> --profile dynamic --enable virtual-bass --enable dialog \
#     --enable level-restore --pipewire-confd-dir <dir> --no-activate
# "dynamic" profile (the XML ships "music" as default), balanced IEQ voicing.
#   virtual-bass: harmonics standing in for the 35-94 Hz the drivers can't play (experimental, issue #14)
#   dialog:       the profile's dialog enhancer, as a fixed ~+1.9 dB bell at 2.5 kHz (DAX gates it on speech)
#   level-restore: gives back the level lost to normalising the IR (the correction peaks at +8.8 dB
#                 at 141 Hz, so mids/treble otherwise sit ~9 dB low); the final limiter takes the peak
#   no autogain:  the profile's volume leveler targets -20 dB and pulled music well below Windows
#   volmax:       the +5 dB loudness boost, on the regulator input (default slot), so the per-band
#                 limiter tames the boosted bass before the brickwall
# Added by hand after the converter run (it emits no virtualizer): a Calf Stereo Tools widener ("widen",
# before "safety") as a stand-in for DAX's surround virtualizer (surround-boost 96 on this profile). The
# converter's DAX captures found no width change on stereo content, so this is an approximation. Set
# its stereo_base (0 = off, 1 = max) in ./dolby/Dolby_Dynamic_Balanced.conf. Also added: "safety", a copy
# of the final limiter placed last, because the virtual-bass mix and the widener both come after the
# converter's limiter and pushed peaks past full scale (measured: 76 full-scale samples in 4 s of noise).
#
# To regenerate: re-run the command above, put @IRS@ back in place of the two absolute .irs paths,
# then run ~/x1-audio/add-widener.py <conf> 0.3, which adds the "widen" and "safety" nodes and links
# (vbe_mix -> widen -> safety -> outputs).
#
# The chain is a WirePlumber smart filter on the internal Speaker sink only (filter.smart.target), so
# headphones and HDMI play unfiltered. It shows up as "Dolby-Dynamic-Balanced (speaker filter)".
# LV2 plugins: LSP (regulator, limiter, MBC, EQ, filters) and Calf (virtual-bass saturator,
# widener); the convolver, copy and mixer nodes are PipeWire built-ins.
let
  irs = ./dolby/Dolby_Dynamic_Balanced.irs;
  conf = builtins.replaceStrings [ "@IRS@" ] [ "${irs}" ] (
    builtins.readFile ./dolby/Dolby_Dynamic_Balanced.conf
  );
in
{
  services.pipewire = {
    configPackages = [
      (pkgs.writeTextDir "share/pipewire/pipewire.conf.d/60-dolby-speakers.conf" conf)
    ];
    extraLv2Packages = [
      pkgs.lsp-plugins
      pkgs.calf
    ];
  };
}
