# SPDX-License-Identifier: GPL-3.0-or-later
# Shell for the tools in this folder: GNU Radio with Qt and gr-osmosdr (Soapy). The overlay switches off the
# tests of pyqtgraph, which fail in some nixpkgs releases and then keep gnuradio.pythonEnv from building.
with import <nixpkgs> {
  overlays = [
    (_: super: {
      pythonPackagesExtensions = super.pythonPackagesExtensions ++ [
        (_: pythonPackages: {
          pyqtgraph = pythonPackages.pyqtgraph.overridePythonAttrs { doCheck = false; };
        })
      ];
    })
  ];
};
mkShell {
  packages = [ (gnuradio.override { extraPackages = [ gnuradioPackages.osmosdr ]; }).pythonEnv ];
  # The python of this environment is not wrapped, so Qt does not find its platform plugins (xcb, wayland) by itself.
  shellHook = ''
    export QT_PLUGIN_PATH="${qt5.qtbase.bin}/${qt5.qtbase.qtPluginPrefix}:${qt5.qtwayland.bin}/${qt5.qtbase.qtPluginPrefix}"
  '';
}
