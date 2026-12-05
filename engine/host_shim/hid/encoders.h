#pragma once
namespace deluge::hid::encoders {
struct EncoderStub {
	bool pending() const { return false; }
};
inline constexpr EncoderStub select{};
} // namespace deluge::hid::encoders
namespace encoders = deluge::hid::encoders;
