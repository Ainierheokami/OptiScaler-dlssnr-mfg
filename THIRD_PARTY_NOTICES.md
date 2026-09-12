# Third-party notices

## dlssg_sm86 runtime (RTX 20/30 MFG)

The `OptiScaler/dlssg_sm86/dlssg_sm86.dll` runtime distributed with this integration is
derived from the GPLv3 `dlssg-to-fsr3` / Coldwood1026 SM75/SM86 work. See
`OptiScaler/dlssg_sm86/THIRD_PARTY_NOTICES.txt` for the upstream references and
pinned commits.

This integration distributes a binary built from that GPLv3-derived code. The
Corresponding Source for the native host and the modifications applied to it is
included in this repository's `OptiScaler/dlssg_sm86/` source tree and its
version-control history.

The runtime embeds model and kernel assets extracted from NVIDIA's
`nvngx_dlssg.dll` (reference: version 310.1.0.0). Those NVIDIA assets are
separate third-party material from this user's local installation; they are
not relicensed by this project or by the GPL.

## DLSS-NR integration

The DLSS-NR module and forwarder were integrated from
[Dagherbou/OptiScaler_DLSSNR](https://github.com/Dagherbou/OptiScaler_DLSSNR).
Its model, `nvngx_dlssnr.dll`, is supplied by the user from a compatible NVIDIA
driver package and is not redistributed here. The colour-composition
attribution and license text are included in
`Licenses/RenoDX_ATTRIBUTION.txt` and the DLSS-NR module documentation.

## MFGAdaUnlock-RenoDx

The NVIDIA Ada multi-frame-generation compatibility implementation includes
work derived from [MFGAdaUnlock-RenoDx](https://github.com/mavismmg/MFGAdaUnlock-RenoDx),
copyright (c) 2026 ImDreamt, under the MIT License.

MIT License

Copyright (c) 2026 ImDreamt

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
