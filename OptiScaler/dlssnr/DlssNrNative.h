#pragma once
#include <string>
namespace DlssNrNative {
void* WrapNvapi(unsigned id,void* original);
// Precision 2 is the OptiScaler-dlssnr-mfg hybrid value; all other values select FP8.
void SetPrecision(unsigned precision);
void SetEnabled(bool enabled);
std::string Status();
}
