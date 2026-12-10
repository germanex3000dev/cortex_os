{
  description = "cortex_os dev environment";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { nixpkgs, ... }:
    let
      system = "x86_64-linux";
      pkgs = nixpkgs.legacyPackages.${system};
    in
    {
      devShells.${system}.default = pkgs.mkShell {
        packages = with pkgs; [
          binutils-unwrapped-all-targets
          gnumake
          gcc
          xorriso
          mtools
          qemu
          gdb
        ];

        LIMINE = "${pkgs.limine}/bin/limine";
        LIMINE_DATA = "${pkgs.limine}/share/limine";
        OVMF_DIR = "${pkgs.OVMF.fd}/FV";
      };
    };
}
