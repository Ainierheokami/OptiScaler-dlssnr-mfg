# Integration notice

**OptiScaler-dlssnr-mfg** is an unofficial integration fork of **OptiScaler**.

- Upstream project: https://github.com/optiscaler/OptiScaler
- DLSS-NR integration source: https://github.com/Dagherbou/OptiScaler_DLSSNR
- Multi Frame Generation integration source: https://github.com/evairx/OptiScaler-MFG

This project is **not** affiliated with, endorsed by, or supported by the upstream
OptiScaler project, its authors (cdozdil and contributors), or NVIDIA. Do not
report integration-specific issues to the upstream project.

## License and modifications

本仓库的 Core 集成代码及 DLSS5Manager 源码按 [GNU GPL v3.0](LICENSE) 发布。
版权归各自作者所有。第三方代码、SDK、运行库和模型保留其原有许可。
项目源码及修改记录见 [GitHub 仓库](https://github.com/Ainierheokami/OptiScaler-dlssnr-mfg)。

OptiScaler is licensed under the **GNU General Public License v3.0** (see
[LICENSE](LICENSE)). This integration is distributed under the same license and does
not relicense any upstream code.

In accordance with GPLv3 section 5(a), modifications made by this integration are
documented by this repository's version control history. Integration-specific
additions include, non-exhaustively:

- The DLSS-NR module, forwarder, composition shaders, exposure tools, and
  associated configuration/menu integration.
- The experimental NVIDIA Multi Frame Generation unlock for Ada (RTX 40) and
  the SM86/SM75 loader for Ampere/Turing (RTX 30/20).
- The unified frame generation menu and its status reporting.
- Streamline DLSS-G presentation work for the OptiFG input path.

## Components and third-party material

- 可选的 `dlssg_sm86` 运行库由用户另行提供，仓库保留加载器、配置和来源说明。
- The Ada MFG compatibility work derived from MFGAdaUnlock-RenoDx (MIT).
- Model and kernel assets extracted from NVIDIA's `nvngx_dlssg.dll`, which are
  separate third-party material and are **not** relicensed by this project.

详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
