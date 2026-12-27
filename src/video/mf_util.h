// Small Media Foundation helpers shared by the encoder and the decoder.
#pragma once

#include <initguid.h>  // the CODECAPI_* and MF GUIDs are defined (selectany) where they are used

#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace coop::video::mf {

using Microsoft::WRL::ComPtr;

inline std::string Hr(const char* what, HRESULT hr) {
  char buf[128];
  std::snprintf(buf, sizeof buf, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
  return buf;
}

// In a function with a `std::string* error` parameter that returns bool.
#define CHECK_HR(expr, what)                   \
  do {                                         \
    const HRESULT hr_ = (expr);                \
    if (FAILED(hr_)) {                         \
      if (error) *error = mf::Hr(what, hr_);   \
      return false;                            \
    }                                          \
  } while (0)

inline void SetUint(ICodecAPI* api, const GUID& key, ULONG value) {
  VARIANT v;
  VariantInit(&v);
  v.vt = VT_UI4;
  v.ulVal = value;
  api->SetValue(&key, &v);  // optional settings: an encoder that lacks one keeps its default
}

inline void SetBool(ICodecAPI* api, const GUID& key, bool value) {
  VARIANT v;
  VariantInit(&v);
  v.vt = VT_BOOL;
  v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
  api->SetValue(&key, &v);
}

inline bool MakeSample(size_t size, ComPtr<IMFSample>& sample, ComPtr<IMFMediaBuffer>& buffer) {
  if (FAILED(MFCreateSample(&sample))) return false;
  if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(size), &buffer))) return false;
  return SUCCEEDED(sample->AddBuffer(buffer.Get()));
}

inline bool CopyIn(IMFMediaBuffer* buffer, const uint8_t* data, size_t size) {
  BYTE* dst = nullptr;
  DWORD max = 0;
  if (FAILED(buffer->Lock(&dst, &max, nullptr))) return false;
  if (max < size) {
    buffer->Unlock();
    return false;
  }
  std::memcpy(dst, data, size);
  buffer->Unlock();
  return SUCCEEDED(buffer->SetCurrentLength(static_cast<DWORD>(size)));
}

inline bool CopyOut(IMFSample* sample, std::vector<uint8_t>& out) {
  ComPtr<IMFMediaBuffer> buffer;
  if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
  BYTE* src = nullptr;
  DWORD len = 0;
  if (FAILED(buffer->Lock(&src, nullptr, &len))) return false;
  out.assign(src, src + len);
  buffer->Unlock();
  return true;
}

// The NAL units of an Annex B buffer as [start code begin, payload begin, end) triples.
struct NalSpan {
  size_t begin, payload, end;
};

inline std::vector<NalSpan> NalSpans(const std::vector<uint8_t>& au) {
  std::vector<NalSpan> spans;
  for (size_t i = 0; i + 2 < au.size();) {
    if (au[i] == 0 && au[i + 1] == 0 && au[i + 2] == 1) {
      const size_t begin = (i > 0 && au[i - 1] == 0) ? i - 1 : i;  // a 4-byte start code
      if (!spans.empty()) spans.back().end = begin;
      spans.push_back({begin, i + 3, au.size()});
      i += 3;
    } else {
      ++i;
    }
  }
  return spans;
}

// A NAL unit's type from its first header byte: H.264 the low 5 bits, H.265 bits 1-6.
inline int NalType(uint8_t first, bool hevc) { return hevc ? (first >> 1) & 0x3F : first & 0x1F; }

inline bool HasNalType(const std::vector<uint8_t>& au, int type, bool hevc = false) {
  for (const NalSpan& s : NalSpans(au)) {
    if (s.payload < au.size() && NalType(au[s.payload], hevc) == type) return true;
  }
  return false;
}

// Drops the NAL units of one type. Filler data (12): AMD's encoder pads CBR frames with it, and
// Microsoft's decoder then held each padded frame until the next one came (one frame of latency,
// 2026-11-28, test/decode_lag.cpp --no-filler); it is also bandwidth for nothing.
inline void DropNalType(std::vector<uint8_t>& au, int type, bool hevc = false) {
  const auto spans = NalSpans(au);
  std::vector<uint8_t> out;
  out.reserve(au.size());
  if (!spans.empty()) out.insert(out.end(), au.begin(), au.begin() + spans.front().begin);
  for (const NalSpan& s : spans) {
    if (s.payload < au.size() && NalType(au[s.payload], hevc) == type) continue;
    out.insert(out.end(), au.begin() + s.begin, au.begin() + s.end);
  }
  au.swap(out);
}

}  // namespace coop::video::mf
