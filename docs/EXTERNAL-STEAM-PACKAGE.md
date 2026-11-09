# External Steam / third-party companion package

The fast-moving project package is built by `package_release.ps1` and contains the project-owned
OptiScaler loader and installer files. Steam, NVIDIA DLSS and Streamline runtime files are kept
outside this repository and are never merged into the core package automatically.

To create both artifacts from a separately obtained companion archive or directory:

```powershell
.\package_release.ps1 -PackageSet Both -SteamPackagePath 'C:\path\to\steam-package.zip'
```

The command writes:

- `release\OptiScaler-core-<version>.zip` — project-owned files for frequent iteration.
- `release\OptiScaler-steam-<version>.zip` — a copied or archived external companion package.
- `release\OptiScaler-steam-<version>.json` — size, source name and SHA-256 metadata.

The companion package input is deliberately not checked in. Keep it in a local `external-packages`
folder or obtain it from the release/source that is responsible for those files. A core-only build
is the default:

```powershell
.\package_release.ps1 -SkipBuild
```

The optional `-IncludeCoreModules` switch adds the small project-side D3D12 Agility and SM86 MFG
modules without pulling in the Steam/NVIDIA runtime bundle.
