#pragma once
#include "common.h"

// Hardware (Media Foundation + D3D11) decoder for the HD movie files, running in its own thread.
// Frames come out as planar 4:2:0 (Y, Cb, Cr) in a small ring, indexed from 0.
struct HdVideo;
HdVideo* Hd_Open(const wchar_t* path, int* w, int* h, int* frames);   // nullptr when the file can't be decoded
// copies frame idx into the three planes; waits up to waitMs for it. false = not available (keep the old picture)
bool Hd_CopyFrame(HdVideo* v, int idx, uint8_t* y, int yPitch, uint8_t* cb, int cbPitch, uint8_t* cr, int crPitch, int waitMs);
// prefill: the decoder thread writes frame idx into the given (spare) buffer ahead of time
void Hd_RequestFill(HdVideo* v, int idx, uint8_t* y, int yPitch, uint8_t* cb, int cbPitch, uint8_t* cr, int crPitch);
// true if frame idx is complete in buffer y; always cancels the pending request (safe to touch the buffer after)
bool Hd_TakeFill(HdVideo* v, int idx, uint8_t* y, int waitMs);
void Hd_Close(HdVideo* v);

