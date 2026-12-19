/* qpstat: how coarsely a stone-cast stream was quantized
 * (docs/desktop-convergence.md, "Found: blocky seconds while a video plays").
 *
 *   qpstat FILE.h264 [FRAMES]
 *
 * FILE: Annex B with an access unit delimiter after each frame, as
 * stone-cast -o writes it. Decodes it (libavcodec, with the encoder's
 * per-block QP exported) and prints, per FRAMES frames (default 60), the mean
 * macroblock QP, the worst frame's mean QP, how many frames reached QP 40,
 * and the bits. Checked against x264 streams at a fixed QP.
 *
 * Build: gcc -O2 -o qpstat qpstat.c $(pkg-config --cflags --libs libavcodec libavutil)
 */
#include <libavcodec/avcodec.h>
#include <libavutil/video_enc_params.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
  FILE *f = fopen(argv[1], "rb"); int fps = argc > 2 ? atoi(argv[2]) : 60;
  fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
  uint8_t *d = malloc(n + AV_INPUT_BUFFER_PADDING_SIZE); if (fread(d, 1, n, f) != (size_t) n) return 1;
  memset(d + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
  const AVCodec *c = avcodec_find_decoder(AV_CODEC_ID_H264);
  AVCodecContext *ctx = avcodec_alloc_context3(c);
  ctx->export_side_data |= AV_CODEC_EXPORT_DATA_VIDEO_ENC_PARAMS;
  ctx->flags |= AV_CODEC_FLAG_LOW_DELAY; ctx->thread_count = 1;
  avcodec_open2(ctx, c, NULL);
  AVPacket *pkt = av_packet_alloc(); AVFrame *fr = av_frame_alloc();
  double sum = 0, worst = 0; long bytes = 0; int k = 0, sec = 0, hi_frames = 0;
  long s = 0;
  for (long i = 4; i + 5 <= n; i++) {
    if (!(d[i] == 0 && d[i+1] == 0 && d[i+2] == 0 && d[i+3] == 1 && (d[i+4] & 31) == 9)) continue;
    pkt->data = d + s; pkt->size = (int) (i - s); s = i + 6;
    if (avcodec_send_packet(ctx, pkt) < 0) continue;
    while (avcodec_receive_frame(ctx, fr) == 0) {
      AVFrameSideData *sd = av_frame_get_side_data(fr, AV_FRAME_DATA_VIDEO_ENC_PARAMS);
      if (!sd) continue;
      AVVideoEncParams *p = (AVVideoEncParams *) sd->data;
      double q = 0;
      for (unsigned b = 0; b < p->nb_blocks; b++) q += p->qp + av_video_enc_params_block(p, b)->delta_qp;
      q = p->nb_blocks ? q / p->nb_blocks : p->qp;
      sum += q; if (q > worst) worst = q; if (q >= 40) hi_frames++;
      bytes += pkt->size;
      if (++k == fps) {
        printf("%3d s: mean QP %4.1f, worst frame %4.1f, frames with QP>=40: %2d, %5.1f Mbit\n", sec, sum / k, worst, hi_frames, bytes * 8 / 1e6);
        sec++; k = 0; sum = worst = 0; bytes = 0; hi_frames = 0;
      }
    }
  }
  return 0;
}
