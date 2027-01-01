#pragma once

#include <cstdint>
#include <cstring>

namespace openremote {

constexpr uint32_t kProtoMagic = 0x5555524Du; // Wire protocol magic
constexpr uint16_t kDefaultSignalPort = 21116;
constexpr uint16_t kDefaultStunPort1  = 21115;
constexpr uint16_t kDefaultStunPort2  = 21118;
constexpr uint16_t kDefaultRelayPort  = 21117;

constexpr uint16_t kMaxUdpPayload = 1200; // Safe MTU without IP fragmentation
constexpr uint8_t  kFecGroupSize  = 6;    // 1 XOR parity packet per 6 data frags
constexpr uint8_t  kMaxDisplays   = 8;

enum PacketType : uint8_t {
    PKT_STUN_REQ       = 1,
    PKT_STUN_RESP      = 2,
    PKT_RELAY_BIND     = 3,
    PKT_RELAY_BIND_ACK = 4,
    PKT_PUNCH_SYN      = 5,
    PKT_PUNCH_ACK      = 6,
    PKT_PING           = 7,
    PKT_PONG           = 8,
    PKT_VIDEO_FRAG     = 10,
    PKT_VIDEO_FEC      = 11,
    PKT_VIDEO_NACK     = 12,
    PKT_REQUEST_IDR    = 13,
    PKT_INPUT_EVENT    = 20,
    PKT_CLIPBOARD      = 21,
    PKT_QOS_CONFIG     = 22,
    PKT_DISPLAY_LIST   = 23, // Host -> Viewer: available monitors + active index
    PKT_SWITCH_DISPLAY = 24, // Viewer -> Host: request switching capture monitor
    PKT_PRIVACY_SCREEN = 25, // Viewer -> Host: enable/disable privacy screen
    PKT_PRIVACY_STATE  = 26, // Host -> Viewer: actual privacy screen state ack
    PKT_CURSOR_SHAPE    = 27, // Host -> Viewer: standard cursor shape / visibility for 0ms local hardware cursor
    PKT_STREAM_META     = 28, // Host -> Viewer: codec/capture/OS/version telemetry for network status popover
    PKT_VIRTUAL_DISPLAY = 29, // Viewer -> Host: create/remove macOS CGVirtualDisplay extended screen
    PKT_WALLPAPER_CHUNK = 30, // Host -> Viewer: JPEG of the wallpaper from hosts up to v1.2.63, now SVC_WALLPAPER
    PKT_SVC_DATA        = 31, // Reliable multiplexed service frame (File Transfer / Terminal / Tunnel / Quick Launch)
    PKT_SVC_ACK         = 32, // Cumulative + SACK ack for PKT_SVC_DATA
    PKT_HOST_STATUS     = 33, // Host -> Viewer: why there is no picture yet (older viewers ignore it)
    PKT_VIDEO_ACK       = 34, // Viewer -> Host: frame fully received, drives the adaptive bitrate
    PKT_AUDIO_FRAME     = 35, // Host -> Viewer: 20 ms of Opus, plus the previous 20 ms again
    PKT_AUDIO_CONFIG    = 36, // Viewer -> Host: wants sound / wants the host silent; repeated every 2 s
    PKT_AUDIO_STATE     = 37, // Host -> Viewer: what became of it
    PKT_HOST_PERF       = 38, // Host -> Viewer: where the time goes, for the viewer's log
    PKT_HOST_UPDATE     = 39, // Host -> Viewer: the host is updating itself
};

enum AudioHostState : uint8_t {
    AUDIO_HOST_OFF         = 0,
    AUDIO_HOST_PLAYING     = 1,
    AUDIO_HOST_UNAVAILABLE = 2, // capture failed (yet)
    AUDIO_HOST_UNSUPPORTED = 3, // system too old
};

constexpr uint8_t AUDIO_FLAG_PAUSE = 0x01; // silence follows, nothing is sent until sound returns

enum HostUpdatePhase : uint8_t {
    HOST_UPDATE_NONE        = 0, // cancelled or failed, the session goes on
    HOST_UPDATE_DOWNLOADING = 1, // the session goes on; repeated twice a second
    HOST_UPDATE_RESTARTING  = 2, // gone in a moment, back with the new version
};

enum HostCaptureState : uint8_t {
    HOST_CAPTURE_READY         = 0,
    HOST_CAPTURE_WAKING        = 1, // display asleep or absent, being woken
    HOST_CAPTURE_NO_PERMISSION = 2, // macOS Screen Recording permission missing
    HOST_CAPTURE_RETRYING      = 3, // capture or encoder failed, retrying
};

enum ServiceId : uint8_t {
    SVC_FS     = 1,
    SVC_TERM   = 2,
    SVC_TUNNEL = 3,
    SVC_LAUNCH = 4,
    SVC_WALLPAPER = 5, // Host -> Viewer: pieces of a JPEG in order, stream_id = its size (older viewers ignore it)
    SVC_CLIPBOARD = 6, // Both ways: pieces of a text in order, stream_id = its size in bytes (older versions ignore it)
};

enum FsOp : uint8_t {
    FS_LIST_REQ  = 1,
    FS_LIST_RESP = 2,
    FS_MKDIR     = 3,
    FS_DELETE    = 4,
    FS_RENAME    = 5,
    FS_GET_REQ   = 6,  // Viewer -> Host: download file
    FS_GET_META  = 7,  // Host -> Viewer: file size / error
    FS_PUT_START = 8,  // Viewer -> Host: upload file start
    FS_CHUNK     = 9,  // Bidirectional file data chunk
    FS_DONE      = 10, // Transfer complete / op ack
    FS_ERROR     = 11,
};

enum TermOp : uint8_t {
    TERM_OPEN   = 1,
    TERM_DATA   = 2,
    TERM_RESIZE = 3,
    TERM_CLOSE  = 4,
};

enum TunnelOp : uint8_t {
    TUN_OPEN     = 1,
    TUN_OPEN_ACK = 2,
    TUN_DATA     = 3,
    TUN_CLOSE    = 4,
};

enum LaunchOp : uint8_t {
    LAUNCH_RUN = 1,
    LAUNCH_ACK = 2,
};

enum ClipboardOp : uint8_t {
    CLIP_BEGIN    = 1, // first piece; takes the place of a text that is not complete yet
    CLIP_MORE     = 2,
    CLIP_TOO_LONG = 3, // a text was copied that is too long to be sent
};

constexpr uint16_t kSvcFlagMore = 0x0001u; // Message continues in next sequential packet

enum StdCursorShape : uint8_t {
    CURSOR_ARROW      = 0,
    CURSOR_IBEAM      = 1,
    CURSOR_HAND       = 2,
    CURSOR_WAIT       = 3,
    CURSOR_BUSY       = 4,
    CURSOR_CROSS      = 5,
    CURSOR_SIZE_HOR   = 6,
    CURSOR_SIZE_VER   = 7,
    CURSOR_SIZE_FDIAG = 8,
    CURSOR_SIZE_BDIAG = 9,
    CURSOR_SIZE_ALL   = 10,
    CURSOR_FORBIDDEN  = 11,
};

enum CaptureMethodId : uint8_t {
    CAPTURE_DXGI = 1,
    CAPTURE_GDI  = 2,
    CAPTURE_SCK  = 3, // macOS ScreenCaptureKit
};

enum VideoCodecId : uint8_t {
    CODEC_AUTO = 0,
    CODEC_H264 = 1,
    CODEC_H265 = 2,
};

enum PacketFlags : uint8_t {
    FLAG_NONE      = 0x00,
    FLAG_VIA_RELAY = 0x01,
    FLAG_KEYFRAME  = 0x02,
    FLAG_RTX       = 0x04,
};

enum PeerRole : uint8_t {
    ROLE_HOST   = 0,
    ROLE_VIEWER = 1,
};

enum InputEventType : uint8_t {
    INPUT_MOUSE_MOVE     = 1, // x, y in [0..65535] normalized within active monitor
    INPUT_MOUSE_DOWN     = 2, // button: 1=left, 2=right, 3=middle
    INPUT_MOUSE_UP       = 3,
    INPUT_MOUSE_WHEEL    = 4, // delta in wheel_delta
    INPUT_KEY_DOWN       = 5, // vk_code + scan_code
    INPUT_KEY_UP         = 6,
    INPUT_SPECIAL_CAD    = 7, // Ctrl+Shift+Esc / Force Quit
    INPUT_SECURE_ATTENTION = 8, // Ctrl+Alt+Del; needs the system service on a Windows host, else like 7
};

#pragma pack(push, 1)

struct UdpHeader {
    uint32_t magic;       // kProtoMagic
    uint8_t  type;        // PacketType
    uint8_t  flags;       // PacketFlags
    uint16_t payload_len; // bytes following this header
    uint32_t relay_token; // session token for Relay routing & peer validation
    uint32_t seq;         // packet sequence or role/sender id
};

struct StunReqPayload {
    uint64_t nonce;
};

struct StunRespPayload {
    uint64_t nonce;
    uint32_t mapped_ipv4; // network byte order (sin_addr.s_addr)
    uint16_t mapped_port; // host byte order
    uint16_t server_port; // host byte order
};

struct RelayBindPayload {
    uint8_t  role;        // PeerRole
    uint8_t  reserved[3];
    uint32_t magic_check; // kProtoMagic
};

struct PunchPayload {
    uint8_t  role;           // PeerRole
    uint8_t  candidate_kind; // 0=LAN, 1=WAN, 2=SYMMETRIC_PREDICT, 3=IPv6
    uint16_t punch_epoch;
    uint64_t timestamp_us;
};

struct PingPayload {
    uint64_t send_time_us;
    uint8_t  path_kind; // 0=P2P, 1=RELAY
    uint8_t  reserved[3];
};

struct VideoFragHeader {
    uint32_t frame_id;
    uint16_t frag_idx;
    uint16_t frag_count;
    uint16_t width;
    uint16_t height;
    uint32_t frame_size;
    uint64_t capture_ts_us;
    uint16_t encode_ms;
    uint16_t codec_id; // 1=H264
};

struct VideoFecHeader {
    uint32_t frame_id;
    uint16_t group_start_idx;
    uint16_t group_count;
    uint16_t frag_count;
    uint16_t max_frag_len;
    uint16_t width;
    uint16_t height;
    uint32_t frame_size;
    uint64_t capture_ts_us;
    uint16_t encode_ms;
    uint16_t codec_id;
};

struct VideoNackHeader {
    uint32_t frame_id;
    uint16_t missing_count;
};

struct InputEventPayload {
    uint8_t  event_type;  // InputEventType
    uint8_t  button;      // mouse button or modifier flags
    uint16_t x;           // normalized [0..65535]
    uint16_t y;           // normalized [0..65535]
    int16_t  wheel_delta; // mouse wheel delta
    uint32_t vk_code;     // Windows Virtual-Key code
    uint32_t scan_code;   // hardware scan code
    uint32_t flags;       // extended key flag etc.
};

struct QosConfigPayload {
    uint32_t target_bitrate_kbps;
    uint16_t target_fps;
    uint16_t max_width;   // 0 = native
    uint16_t max_height;  // 0 = native
    uint8_t  fec_enabled; // 1 = enabled
    uint8_t  codec_type;  // 0 = unchanged, 1 = H.264, 2 = H.265 (HEVC)
    uint16_t view_width;  // the viewer's picture area in pixels: a very large display is captured in that size
    uint16_t view_height; // 0 = not told (older viewers end before view_width)
};
constexpr size_t kQosConfigMinSize = 12;

struct DisplayInfoWire {
    uint8_t  index;
    uint8_t  is_primary;
    uint16_t width;
    uint16_t height;
    int16_t  left;
    int16_t  top;
    uint32_t display_id; // Hardware display ID (macOS CGDirectDisplayID / Windows monitor id)
    char     name[32];   // UTF-8 monitor model name (e.g. "Built-in Retina", "DELL U2723QE")
};

struct DisplayListPayload {
    uint8_t  count;             // <= kMaxDisplays
    uint8_t  active_index;      // currently captured monitor index
    uint8_t  flags;             // bit0: supports_virtual_display, bit1: virtual_display_active
    uint8_t  reserved;
    uint32_t active_display_id; // Hardware display ID of active screen
    DisplayInfoWire displays[kMaxDisplays];
};

struct SwitchDisplayPayload {
    uint8_t  display_index;
    uint8_t  take_focus;  // 1 = also move keyboard focus to the front window on that display (0 from older viewers)
    uint8_t  reserved[2];
    uint32_t display_id; // Exact hardware display ID (0 = fallback to display_index)
};

struct VirtualDisplayPayload {
    uint8_t  enable; // 1 = create extended virtual display, 0 = destroy virtual display
    uint8_t  reserved[3];
    uint16_t width;  // desired width (0 = 1920)
    uint16_t height; // desired height (0 = 1080)
};

struct PrivacyScreenPayload {
    uint8_t enable;    // 1 = enable blackout overlay, 0 = disable
    uint8_t supported; // used in PKT_PRIVACY_STATE reply
    uint8_t reserved[2];
};

struct CursorShapePayload {
    uint8_t  visible;   // 1 = visible, 0 = hidden (e.g. 3D game lock)
    uint8_t  std_shape; // StdCursorShape
    uint16_t reserved;
};

struct StreamMetaPayload {
    uint8_t is_hw_encoder; // 1 = hardware, 0 = software
    uint8_t codec_type;    // 1 = H264, 2 = H265
    uint8_t capture_type;  // CaptureMethodId
    uint8_t reserved;
    char    host_os[40];
    char    host_version[20];
};

struct HostPerfPayload { // about the last second
    uint16_t capture_fps;     // frames the system delivered
    uint16_t sent_fps;
    uint16_t encode_ms_x10;   // average
    uint16_t held_ms;         // time spent waiting for the link
    uint16_t longest_gap_ms;  // between two frames sent
    uint16_t changed_permille; // largest part of the screen changed at once
    uint32_t rate_kbps;
    uint16_t width;           // of the picture sent
    char     host_version[20];
};

struct AudioFrameHeader { // followed by cur_len + prev_len bytes
    uint32_t seq;
    uint8_t  flags;
    uint8_t  reserved;
    uint16_t cur_len;
    uint16_t prev_len;
};

struct AudioConfigPayload {
    uint8_t enable;
    uint8_t mute_host;
    uint8_t reserved[2];
};

struct AudioStatePayload {
    uint8_t state; // AudioHostState
    uint8_t host_muted;
    uint8_t reserved[2];
};

struct VideoAckPayload {
    uint32_t frame_id;
};

struct HostStatusPayload {
    uint8_t  capture_state; // HostCaptureState
    uint8_t  reserved;
    uint16_t down_seconds;  // how long the host has been without a picture
};

struct HostUpdatePayload {
    uint8_t phase;   // HostUpdatePhase
    uint8_t percent; // of the download
    uint8_t reserved[2];
};

struct WallpaperChunkHeader {
    uint32_t total_size;
    uint16_t chunk_idx;
    uint16_t chunk_count;
};

struct ReliableFrameHeader {
    uint32_t msg_seq;
    uint8_t  svc_id;    // ServiceId
    uint8_t  op;        // FsOp / TermOp / TunnelOp / LaunchOp
    uint16_t flags;     // kSvcFlagMore
    uint32_t stream_id; // transfer_id / term_id / tunnel_conn_id
};

struct TermSizePayload { // TERM_OPEN, TERM_RESIZE
    uint16_t cols;
    uint16_t rows;
};

struct ReliableAckHeader {
    uint32_t ack_seq;   // highest contiguous msg_seq received (0 = none)
    uint32_t sack_mask; // bit i (0..31) set => ack_seq + 1 + i received
};

#pragma pack(pop)

static_assert(sizeof(UdpHeader) == 16, "UdpHeader must be 16 bytes");

} // namespace openremote
