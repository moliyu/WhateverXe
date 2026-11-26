#include "kern_wex_gva_board_policy.hpp"
#include <cassert>
#include <cstdio>

int main() {
	using namespace WexGvaBoardPolicy;

	// Key matching
	assert(isBoardIdKey("board-id"));
	assert(!isBoardIdKey(nullptr));
	assert(!isBoardIdKey(""));
	assert(!isBoardIdKey("board-id "));
	assert(!isBoardIdKey("board-i"));
	assert(!isBoardIdKey("model"));

	// Process name matching: strictly Apple VideoToolbox XPC services only
	assert(serviceForName("VTDecoderXPCService") == Service::Decoder);
	assert(serviceForName("VTEncoderXPCService") == Service::Encoder);
	assert(serviceForName(nullptr) == Service::None);
	assert(serviceForName("") == Service::None);
	assert(serviceForName("kernel_task") == Service::None);
	assert(serviceForName("WindowServer") == Service::None);
	assert(serviceForName("Google Chrome Helper (GPU)") == Service::None);
	assert(serviceForName("com.apple.WebKit.GPU") == Service::None);
	assert(serviceForName("VTDecoderXPCService2") == Service::None);
	assert(serviceForName("VTDecoderXPCServic") == Service::None);

	// Cryptographic Apple platform binary + signing identity enforcement
	assert(signingAllowed(Service::Decoder, "com.apple.coremedia.videodecoder", true, true));
	assert(signingAllowed(Service::Encoder, "com.apple.coremedia.videoencoder", true, true));
	// Cross-service mismatch rejected
	assert(!signingAllowed(Service::Decoder, "com.apple.coremedia.videoencoder", true, true));
	assert(!signingAllowed(Service::Encoder, "com.apple.coremedia.videodecoder", true, true));
	// Non-platform or invalid signature rejected
	assert(!signingAllowed(Service::Decoder, "com.apple.coremedia.videodecoder", false, true));
	assert(!signingAllowed(Service::Decoder, "com.apple.coremedia.videodecoder", true, false));
	assert(!signingAllowed(Service::Encoder, "com.apple.coremedia.videoencoder", false, true));
	assert(!signingAllowed(Service::Encoder, "com.apple.coremedia.videoencoder", true, false));
	assert(!signingAllowed(Service::Decoder, nullptr, true, true));
	assert(!signingAllowed(Service::None, "com.apple.coremedia.videodecoder", true, true));

	// Exact MacPro7,1 board-id payload matching (21 bytes including NUL)
	static_assert(sizeof(MacPro71) == 21, "MacPro7,1 board-id length");
	static_assert(sizeof(IMac201) == 21, "iMac20,1 board-id length");
	assert(isMacPro71BoardData(MacPro71, sizeof(MacPro71)));
	assert(!isMacPro71BoardData(MacPro71, sizeof(MacPro71) - 1));
	assert(!isMacPro71BoardData(IMac201, sizeof(IMac201)));
	assert(!isMacPro71BoardData(nullptr, sizeof(MacPro71)));
	assert(!isMacPro71BoardData("Mac-27AD2F918AE68F61X", 22));

	puts("WEX GVA VideoToolbox XPC board filter policy passed");
	return 0;
}
