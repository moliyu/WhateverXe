// Pure policy for scoping iMac20,1 board-id presentation strictly to Apple's
// VideoToolbox decoder/encoder XPC services on MacPro7,1 hosts
// (-wex-gva-imac20 for decoder+encoder, -wex-gva-imac20-dec for decoder-only).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace WexGvaBoardPolicy {

constexpr char BoardIdKey[] = "board-id";
constexpr char MacPro71[] = "Mac-27AD2F918AE68F61";
constexpr char IMac201[] = "Mac-CFF7D910A743CAAF";

enum class Mode : uint8_t {
	Disabled = 0,
	DecoderOnly = 1,
	DecoderAndEncoder = 2,
};

enum class Service : uint8_t {
	None = 0,
	Decoder = 1,
	Encoder = 2,
};

inline Mode resolveMode(bool fullArg, bool decOnlyArg) {
	if (decOnlyArg)
		return Mode::DecoderOnly;
	if (fullArg)
		return Mode::DecoderAndEncoder;
	return Mode::Disabled;
}

inline bool serviceEnabledForMode(Mode mode, Service service) {
	switch (mode) {
		case Mode::DecoderOnly:
			return service == Service::Decoder;
		case Mode::DecoderAndEncoder:
			return service == Service::Decoder || service == Service::Encoder;
		case Mode::Disabled:
			return false;
	}
	return false;
}

inline const char *modeName(Mode mode) {
	switch (mode) {
		case Mode::DecoderOnly:
			return "decoder-only";
		case Mode::DecoderAndEncoder:
			return "decoder+encoder";
		case Mode::Disabled:
			return "disabled";
	}
	return "disabled";
}

inline bool isBoardIdKey(const char *key) {
	return key && key[0] == 'b' && strcmp(key, BoardIdKey) == 0;
}

inline Service serviceForName(const char *procName) {
	if (!procName || procName[0] != 'V' || procName[1] != 'T')
		return Service::None;
	if (strcmp(procName, "VTDecoderXPCService") == 0)
		return Service::Decoder;
	if (strcmp(procName, "VTEncoderXPCService") == 0)
		return Service::Encoder;
	return Service::None;
}

inline bool signingAllowed(Service service, const char *identity, bool platform, bool valid) {
	if (!platform || !valid || !identity)
		return false;
	switch (service) {
		case Service::Decoder:
			return strcmp(identity, "com.apple.coremedia.videodecoder") == 0;
		case Service::Encoder:
			return strcmp(identity, "com.apple.coremedia.videoencoder") == 0;
		case Service::None:
			return false;
	}
	return false;
}

inline bool isMacPro71BoardData(const void *bytes, size_t length) {
	return bytes && length == sizeof(MacPro71) && memcmp(bytes, MacPro71, sizeof(MacPro71)) == 0;
}

}
