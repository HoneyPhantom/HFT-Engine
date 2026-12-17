#include "hft/feed/pcap_replay.hpp"

#include <cstring>

namespace hft::feed {

namespace {

constexpr std::uint32_t kPcapMagicUsec = 0xA1B2C3D4U;
constexpr std::uint32_t kPcapMagicNsec = 0xA1B23C4DU;
constexpr std::uint32_t kLinkTypeEthernet = 1U;
constexpr std::uint32_t kLinkTypeUser0 = 147U;

#pragma pack(push, 1)
struct PcapGlobalHeader {
    std::uint32_t magic_number;
    std::uint16_t version_major;
    std::uint16_t version_minor;
    std::int32_t thiszone;
    std::uint32_t sigfigs;
    std::uint32_t snaplen;
    std::uint32_t network;
};

struct PcapPacketHeader {
    std::uint32_t ts_sec;
    std::uint32_t ts_subsec;
    std::uint32_t incl_len;
    std::uint32_t orig_len;
};
#pragma pack(pop)

constexpr std::size_t kEthHeaderLen = 14;
constexpr std::size_t kMinIpHeaderLen = 20;
constexpr std::size_t kUdpHeaderLen = 8;

}  // namespace

PcapWriter::~PcapWriter() {
    close();
}

bool PcapWriter::open(const char* path, bool wrap_eth_ip_udp) noexcept {
    close();
    fp_ = std::fopen(path, "wb");
    if (fp_ == nullptr) {
        return false;
    }
    wrap_eth_ip_udp_ = wrap_eth_ip_udp;

    const PcapGlobalHeader hdr{
        .magic_number = kPcapMagicNsec,
        .version_major = 2,
        .version_minor = 4,
        .thiszone = 0,
        .sigfigs = 0,
        .snaplen = 65535,
        .network = wrap_eth_ip_udp ? kLinkTypeEthernet : kLinkTypeUser0,
    };
    if (std::fwrite(&hdr, sizeof(hdr), 1, fp_) != 1) {
        close();
        return false;
    }
    return true;
}

void PcapWriter::close() noexcept {
    if (fp_ != nullptr) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
}

bool PcapWriter::write_packet(const common::MdMessage& msg, std::uint64_t ts_ns) noexcept {
    if (fp_ == nullptr) {
        return false;
    }
    const std::uint32_t sec = static_cast<std::uint32_t>(ts_ns / 1'000'000'000ULL);
    const std::uint32_t nsec = static_cast<std::uint32_t>(ts_ns % 1'000'000'000ULL);

    if (!wrap_eth_ip_udp_) {
        const PcapPacketHeader phdr{sec, nsec, sizeof(msg), sizeof(msg)};
        return std::fwrite(&phdr, sizeof(phdr), 1, fp_) == 1 &&
               std::fwrite(&msg, sizeof(msg), 1, fp_) == 1;
    }

    constexpr std::size_t kHdrLen = kEthHeaderLen + kMinIpHeaderLen + kUdpHeaderLen;
    std::uint8_t frame[kHdrLen + sizeof(common::MdMessage)]{};
    frame[12] = 0x08;
    frame[13] = 0x00;  // IPv4 EtherType
    frame[14] = 0x45;  // IPv4, IHL=5 (20 bytes)
    const std::uint16_t ip_total =
        static_cast<std::uint16_t>(kMinIpHeaderLen + kUdpHeaderLen + sizeof(msg));
    frame[16] = static_cast<std::uint8_t>(ip_total >> 8);
    frame[17] = static_cast<std::uint8_t>(ip_total & 0xFFU);
    frame[23] = 17;  // UDP
    const std::uint16_t udp_len =
        static_cast<std::uint16_t>(kUdpHeaderLen + sizeof(msg));
    frame[38] = static_cast<std::uint8_t>(udp_len >> 8);
    frame[39] = static_cast<std::uint8_t>(udp_len & 0xFFU);
    std::memcpy(frame + kHdrLen, &msg, sizeof(msg));

    const auto total_len = static_cast<std::uint32_t>(sizeof(frame));
    const PcapPacketHeader phdr{sec, nsec, total_len, total_len};
    return std::fwrite(&phdr, sizeof(phdr), 1, fp_) == 1 &&
           std::fwrite(frame, sizeof(frame), 1, fp_) == 1;
}

PcapReader::~PcapReader() {
    close();
}

bool PcapReader::open(const char* path) noexcept {
    close();
    fp_ = std::fopen(path, "rb");
    if (fp_ == nullptr) {
        return false;
    }
    PcapGlobalHeader hdr{};
    if (std::fread(&hdr, sizeof(hdr), 1, fp_) != 1) {
        close();
        return false;
    }
    if (hdr.magic_number == kPcapMagicNsec) {
        ns_resolution_ = true;
    } else if (hdr.magic_number == kPcapMagicUsec) {
        ns_resolution_ = false;
    } else {
        close();
        return false;
    }
    linktype_ = hdr.network;
    scratch_.reserve(4096);
    return true;
}

void PcapReader::close() noexcept {
    if (fp_ != nullptr) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
}

bool PcapReader::next(common::MdMessage& out, std::uint64_t* capture_ts_ns) noexcept {
    if (fp_ == nullptr) {
        return false;
    }
    PcapPacketHeader phdr{};
    while (std::fread(&phdr, sizeof(phdr), 1, fp_) == 1) {
        if (phdr.incl_len > 65535U) {
            return false;
        }
        scratch_.resize(phdr.incl_len);
        if (phdr.incl_len > 0 && std::fread(scratch_.data(), phdr.incl_len, 1, fp_) != 1) {
            return false;
        }

        std::size_t payload_offset = 0;
        if (linktype_ == kLinkTypeEthernet) {
            if (scratch_.size() < kEthHeaderLen + kMinIpHeaderLen + kUdpHeaderLen) {
                continue;
            }
            const std::uint8_t ihl = static_cast<std::uint8_t>((scratch_[kEthHeaderLen] & 0x0FU) * 4U);
            payload_offset = kEthHeaderLen + ihl + kUdpHeaderLen;
        }

        if (payload_offset + sizeof(common::MdMessage) > scratch_.size()) {
            continue;
        }

        const auto slice = std::span<const std::uint8_t>(
            scratch_.data() + payload_offset, scratch_.size() - payload_offset);
        if (ZeroCopyDecoder::decode(slice, out) == DecodeStatus::kOk) {
            if (capture_ts_ns != nullptr) {
                const std::uint64_t sub_ns = ns_resolution_
                                                 ? static_cast<std::uint64_t>(phdr.ts_subsec)
                                                 : static_cast<std::uint64_t>(phdr.ts_subsec) * 1000ULL;
                *capture_ts_ns =
                    static_cast<std::uint64_t>(phdr.ts_sec) * 1'000'000'000ULL + sub_ns;
            }
            return true;
        }
    }
    return false;
}

}  // namespace hft::feed
