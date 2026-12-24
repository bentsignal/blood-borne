// The original's libSceAvPlayer for gpu_tests/video.blood: its functions as the game finds them, and the copy of a
// picture.
#include <cstring>
#include "core/libraries/libs.h"
#include "core/libraries/videodec/video_utils.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/frame.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
uintptr_t bbgpu_resolve(const char *nid);
void runtime_file_configure(const char *app0, const char *user);
int runtime_file_translate(const char *guest, char *out, size_t size);
void runtime_thread_attach_host(const char *name);
}
namespace Libraries::AvPlayer { void RegisterLib(Core::Loader::SymbolsResolver *); }
#define REF extern "C" __declspec(dllexport)

REF uintptr_t ref_video_function(const char *nid) {
    static Core::Loader::SymbolsResolver resolver;
    static const bool registered = (Libraries::AvPlayer::RegisterLib(&resolver), true);
    return registered ? bbgpu_resolve(nid) : 0;
}
REF void ref_video_copy(u8 *to, u64 room, const AVFrame *from) { Libraries::Videodec::CopyNV12Data(to, room, *from); }
REF void ref_video_files(const char *app0, const char *user) { runtime_file_configure(app0, user); }
REF int ref_video_translate(const char *guest, char *out, size_t room) { return runtime_file_translate(guest, out, room); }
REF void ref_video_attach(const char *name) { runtime_thread_attach_host(name); }
// The first byte that differs in `n` bytes, or `n`.
REF u64 ref_video_differ(const u8 *a, const u8 *b, u64 n) {
    if (!std::memcmp(a, b, n)) return n;
    u64 i = 0;
    while (a[i] == b[i]) ++i;
    return i;
}

// Where gpu/video.blood looks in FFmpeg's structures.
#define AT(type, field, offset, bytes) static_assert(offsetof(type, field) == offset && sizeof(type::field) == bytes)
AT(AVFormatContext, pb, 32, 8);
AT(AVFormatContext, nb_streams, 44, 4);
AT(AVFormatContext, streams, 48, 8);
AT(AVFormatContext, duration, 104, 8);
AT(AVFormatContext, flags, 128, 4);
AT(AVStream, codecpar, 16, 8);
AT(AVStream, time_base, 32, 8);
AT(AVStream, duration, 48, 8);
AT(AVStream, metadata, 80, 8);
AT(AVCodecParameters, codec_type, 0, 4);
AT(AVCodecParameters, codec_id, 4, 4);
AT(AVCodecParameters, width, 72, 4);
AT(AVCodecParameters, height, 76, 4);
AT(AVCodecParameters, ch_layout, 128, 24);
AT(AVCodecParameters, sample_rate, 152, 4);
AT(AVChannelLayout, nb_channels, 4, 4);
AT(AVCodecContext, width, 112, 4);
AT(AVCodecContext, height, 116, 4);
AT(AVPacket, stream_index, 36, 4);
AT(AVIOContext, buffer, 8, 8);
AT(AVDictionaryEntry, value, 8, 8);
AT(AVRational, num, 0, 4);
AT(AVRational, den, 4, 4);
AT(AVFrame, data, 0, 64);
AT(AVFrame, linesize, 64, 32);
AT(AVFrame, width, 104, 4);
AT(AVFrame, height, 108, 4);
AT(AVFrame, nb_samples, 112, 4);
AT(AVFrame, format, 116, 4);
AT(AVFrame, sample_aspect_ratio, 124, 8);
AT(AVFrame, pts, 136, 8);
AT(AVFrame, pkt_dts, 144, 8);
AT(AVFrame, sample_rate, 180, 4);
AT(AVFrame, best_effort_timestamp, 304, 8);
AT(AVFrame, crop_top, 344, 8);
AT(AVFrame, crop_bottom, 352, 8);
AT(AVFrame, crop_left, 360, 8);
AT(AVFrame, crop_right, 368, 8);
AT(AVFrame, ch_layout, 384, 24);
static_assert(AV_CODEC_ID_H264 == 27 && AV_CODEC_ID_HEVC == 172 && AV_CODEC_ID_AAC == 86018);
static_assert(AVMEDIA_TYPE_VIDEO == 0 && AVMEDIA_TYPE_AUDIO == 1 && AV_PIX_FMT_NV12 == 23 && AV_SAMPLE_FMT_S16 == 1);
static_assert(AVFMT_FLAG_CUSTOM_IO == 0x80 && SWS_FAST_BILINEAR == 1 && AVSEEK_SIZE == 0x10000 && AVERROR_EOF == -541478725 && AVERROR(EAGAIN) == -11);
