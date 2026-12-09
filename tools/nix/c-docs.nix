{ pkgs, version }:
pkgs.stdenv.mkDerivation {
  pname = "docs";
  inherit version;
  src = pkgs.lib.cleanSource ../..;
  nativeBuildInputs = [ pkgs.doxygen ];
  buildPhase = ''tools/scripts/run-doxygen.sh'';
  installPhase = ''mkdir -p $out; cp -av sdk/c-ffi/html sdk/c-ffi/xml $out'';
}
