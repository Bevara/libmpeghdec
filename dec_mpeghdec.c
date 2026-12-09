/*
 *			GPAC - Multimedia Framework C SDK
 *
 *			Authors: Jean Le Feuvre
 *			Copyright (c) Telecom ParisTech 2023-2024
 *					All rights reserved
 *
 *  This file is part of GPAC / MPEG-H Audio decoder using IIS MPEGHDecoder filter
 *
 *  GPAC is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU Lesser General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  GPAC is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU Lesser General Public License for more details.
 *
 *  You should have received a copy of the GNU Lesser General Public
 *  License along with this library; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 *  Adapted for the Bevara player (2026, Bevara Technologies, LLC) from
 *  GPAC's src/filters/dec_mpeghdec.c:
 *
 *  - A link in a chain, like libfdkaac: isobmff demuxes the MP4 and emits a
 *    GF_CODECID_MHAS pid (mhm1, configuration in band) or GF_CODECID_MPHA
 *    (mha1, configuration in the mhaC box, passed as decoder config).
 *  - Output is 16-bit PCM (rounded from the decoder's 32-bit samples), not
 *    S32: the audio tag's WAV path is written for S16.
 *  - The output geometry is declared in configure_pid, where GPAC resolves
 *    the graph:
 *    the decoder renders to a fixed target layout, so the channel count is
 *    known before the first frame. mhm1 sample entries say 0 channels, which
 *    the upstream filter copied to its output pid.
 *  - Timestamps are output in samples (TIMESCALE = sample rate), from the
 *    decoder's own presentation time, and each packet carries its duration.
 *
 *  The page cannot pass filter arguments (with= only names modules): the target
 *  layout stays at its default, CICP 2 (stereo), which renders any MPEG-H
 *  scene - channel bed, objects, HOA - for two loudspeakers. Loudness and
 *  DRC keep the decoder's defaults (normalisation to -24 LKFS, DRC only to
 *  prevent clipping), which MPEG-H decoders are expected to apply and which
 *  Fraunhofer's mpeghDecoder tool applies too: the output is the one the
 *  reference tool writes.
 */

#include <gpac/filters.h>
#include <gpac/constants.h>
#include <string.h>

#include "mpeghdecoder.h"

/* One rendered frame is at most 3072 samples per channel (mpeghdecoder.h);
   24 channels is the largest CICP layout (22.2 with two LFE, CICP 13). */
#define MPEGH_MAX_FRAME_SIZE 3072
#define MPEGH_MAX_CHANNELS 24

typedef struct
{
	u32 cicp_idx;
	HANDLE_MPEGH_DECODER_CONTEXT codec;

	u32 sample_rate, timescale, nb_chan;

	GF_FilterPid *ipid, *opid;
	u32 cfg_crc;
	u32 flush_state;
	s32 pcm[MPEGH_MAX_FRAME_SIZE * MPEGH_MAX_CHANNELS];
} MPEGHDecCtx;

/* Loudspeaker count of each CICP setup the decoder can render to
   (ISO/IEC 23091-3, ChannelConfiguration). 0: not a valid target. */
static u32 mpegh_cicp_channels(u32 cicp)
{
	static const u8 nb[] = {0, 1, 2, 3, 4, 5, 6, 8, 0, 3, 4, 7, 8, 24, 8, 12, 10, 12, 14, 12, 14};
	return (cicp < sizeof(nb)) ? nb[cicp] : 0;
}

static void mpegh_dec_set_output(MPEGHDecCtx *ctx)
{
	u64 layout = 0;
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_SAMPLE_RATE, &PROP_UINT(ctx->sample_rate));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_TIMESCALE, &PROP_UINT(ctx->sample_rate));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_NUM_CHANNELS, &PROP_UINT(ctx->nb_chan));
	if (ctx->nb_chan == 1)
		layout = GF_AUDIO_CH_FRONT_CENTER;
	else if (ctx->nb_chan == 2)
		layout = GF_AUDIO_CH_FRONT_LEFT | GF_AUDIO_CH_FRONT_RIGHT;
	if (layout)
		gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CHANNEL_LAYOUT, &PROP_LONGUINT(layout));
	else
		gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CHANNEL_LAYOUT, NULL);
}

static GF_Err mpegh_dec_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	const GF_PropertyValue *p, *dsi;
	u32 codec_id;
	MPEGHDecCtx *ctx = gf_filter_get_udta(filter);

	if (is_remove)
	{
		if (ctx->opid)
		{
			gf_filter_pid_remove(ctx->opid);
			ctx->opid = NULL;
		}
		ctx->ipid = NULL;
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;

	if (!mpegh_cicp_channels(ctx->cicp_idx))
	{
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[MPEGHDec] CICP %d is not a loudspeaker setup the decoder renders to\n", ctx->cicp_idx));
		return GF_BAD_PARAM;
	}

	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);
	gf_filter_pid_copy_properties(ctx->opid, pid);
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CODECID, &PROP_UINT(GF_CODECID_RAW));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_AUDIO_FORMAT, &PROP_UINT(GF_AUDIO_FMT_S16));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_DECODER_CONFIG, NULL);
	/* the decoder works from presentation timestamps and drops what the
	   container asks to skip itself; nothing downstream must do it again */
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_DELAY, NULL);
	ctx->ipid = pid;

	p = gf_filter_pid_get_property(pid, GF_PROP_PID_CODECID);
	codec_id = p ? p->value.uint : 0;
	p = gf_filter_pid_get_property(pid, GF_PROP_PID_TIMESCALE);
	ctx->timescale = (p && p->value.uint) ? p->value.uint : 1000;
	/* MPEG-H is coded at 48 kHz in every broadcast profile; the decoder
	   reports the real rate with the first frame and process() follows. */
	p = gf_filter_pid_get_property(pid, GF_PROP_PID_SAMPLE_RATE);
	ctx->sample_rate = (p && p->value.uint) ? p->value.uint : 48000;
	ctx->nb_chan = mpegh_cicp_channels(ctx->cicp_idx);
	mpegh_dec_set_output(ctx);

	p = gf_filter_pid_get_property(pid, GF_PROP_PID_NO_PRIMING);
	//force re-priming
	if (p && !p->value.boolean)
		ctx->cfg_crc = 0;

	if (codec_id == GF_CODECID_MPHA)
	{
		dsi = gf_filter_pid_get_property(pid, GF_PROP_PID_DECODER_CONFIG);
		if (dsi && dsi->value.data.ptr && dsi->value.data.size)
		{
			u32 ex_crc = gf_crc_32(dsi->value.data.ptr, dsi->value.data.size);
			if (ctx->codec && (ctx->cfg_crc == ex_crc))
				goto done;
			ctx->cfg_crc = ex_crc;
		}
		else
		{
			GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[MPEGHDec] mha1 stream without mhaC configuration\n"));
			return GF_NON_COMPLIANT_BITSTREAM;
		}
	}
	else
	{
		dsi = NULL;
	}

	if (!ctx->codec)
		ctx->codec = mpeghdecoder_init((int32_t)ctx->cicp_idx);
	if (!ctx->codec)
	{
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[MPEGHDec] Error initializing decoder\n"));
		return GF_IO_ERR;
	}

	if (dsi)
	{
		/* MHADecoderConfigurationRecord: version, profile/level, reference
		   channel layout and a 16-bit length come before mpegh3daConfig() */
		if (dsi->value.data.size > 5)
		{
			MPEGH_DECODER_ERROR err = mpeghdecoder_setMhaConfig(ctx->codec, dsi->value.data.ptr + 5, dsi->value.data.size - 5);
			if (err != MPEGH_DEC_OK)
			{
				GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[MPEGHDec] mpegh3daConfig rejected (error %d)\n", err));
				return GF_NON_COMPLIANT_BITSTREAM;
			}
		}
		else
		{
			GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[MPEGHDec] Invalid decoder config, at least 5 bytes expected got %d\n", dsi->value.data.size));
			return GF_NON_COMPLIANT_BITSTREAM;
		}
	}

done:
	gf_filter_pid_set_framing_mode(pid, GF_TRUE);
	return GF_OK;
}

/* Rounds the decoder's full-scale 32-bit samples to 16 bits. */
static void mpegh_dec_to_s16(const s32 *in, s16 *out, u32 nb)
{
	u32 i;
	for (i = 0; i < nb; i++)
	{
		s64 v = ((s64)in[i] + 0x8000) >> 16;
		if (v > 32767)
			v = 32767;
		else if (v < -32768)
			v = -32768;
		out[i] = (s16)v;
	}
}

static GF_Err mpegh_dec_process(GF_Filter *filter)
{
	MPEGHDecCtx *ctx = gf_filter_get_udta(filter);
	u32 pck_size;
	Bool is_eos = GF_FALSE;
	MPEGH_DECODER_ERROR err;
	GF_FilterPacket *pck;

	if (!ctx->codec)
		return GF_OK;

	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		is_eos = gf_filter_pid_is_eos(ctx->ipid);
		if (!is_eos)
			return GF_OK;
		if (!ctx->flush_state)
		{
			err = mpeghdecoder_flushAndGet(ctx->codec);
			if (err != MPEGH_DEC_OK)
			{
				GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[MPEGHDec] Error flushing: %d\n", err));
			}
			ctx->flush_state = 1;
		}
		else if (ctx->flush_state == 2)
		{
			return GF_EOS;
		}
	}
	else
	{
		const u8 *data = gf_filter_pck_get_data(pck, &pck_size);
		u64 ts = gf_filter_pck_get_cts(pck);
		if (gf_filter_pck_get_seek_flag(pck))
			mpeghdecoder_flush(ctx->codec);

		ts = gf_timestamp_rescale(ts, ctx->timescale, 1000000000);
		err = mpeghdecoder_process(ctx->codec, data, pck_size, ts);

		if (err == MPEGH_DEC_NEEDS_RESTART)
		{
			mpeghdecoder_destroy(ctx->codec);
			ctx->codec = NULL;
			ctx->cfg_crc = 0;
			//reconfig and keep packet
			return mpegh_dec_configure_pid(filter, ctx->ipid, GF_FALSE);
		}
		if (err != MPEGH_DEC_OK)
		{
			GF_LOG(GF_LOG_WARNING, GF_LOG_CODEC, ("[MPEGHDec] Error queuing frame: %d\n", err));
		}
		gf_filter_pid_drop_packet(ctx->ipid);
	}

	while (1)
	{
		u8 *output;
		u32 nb;
		u64 cts;
		GF_FilterPacket *dst_pck;
		MPEGH_DECODER_OUTPUT_INFO info;

		err = mpeghdecoder_getSamples(ctx->codec, ctx->pcm, MPEGH_MAX_FRAME_SIZE * MPEGH_MAX_CHANNELS, &info);
		if (err == MPEGH_DEC_FEED_DATA)
		{
			if (is_eos)
			{
				gf_filter_pid_set_eos(ctx->opid);
				ctx->flush_state = 2;
				return GF_EOS;
			}
			return GF_OK;
		}
		if (err != MPEGH_DEC_OK)
		{
			GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[MPEGHDec] Error getting samples: %d\n", err));
			return GF_NON_COMPLIANT_BITSTREAM;
		}
		if ((info.numSamplesPerChannel <= 0) || (info.numChannels <= 0))
			continue;

		if (((u32)info.sampleRate != ctx->sample_rate) || ((u32)info.numChannels != ctx->nb_chan))
		{
			ctx->sample_rate = info.sampleRate;
			ctx->nb_chan = info.numChannels;
			mpegh_dec_set_output(ctx);
		}

		nb = (u32)info.numSamplesPerChannel * ctx->nb_chan;
		dst_pck = gf_filter_pck_new_alloc(ctx->opid, nb * 2, &output);
		if (!dst_pck)
			return GF_OUT_OF_MEM;
		mpegh_dec_to_s16(ctx->pcm, (s16 *)output, nb);

		cts = gf_timestamp_rescale(info.pts, 1000000000, ctx->sample_rate);
		gf_filter_pck_set_cts(dst_pck, cts);
		gf_filter_pck_set_dts(dst_pck, cts);
		gf_filter_pck_set_duration(dst_pck, (u32)info.numSamplesPerChannel);
		gf_filter_pck_set_sap(dst_pck, GF_FILTER_SAP_1);
		gf_filter_pck_send(dst_pck);
	}
	return GF_OK;
}

static Bool mpegh_dec_process_event(GF_Filter *filter, const GF_FilterEvent *evt)
{
	if (evt->base.type == GF_FEVT_STOP)
	{
		MPEGHDecCtx *ctx = gf_filter_get_udta(filter);
		if (ctx->codec)
			mpeghdecoder_flush(ctx->codec);
		ctx->flush_state = 0;
	}
	return GF_FALSE;
}

static void mpegh_dec_finalize(GF_Filter *filter)
{
	MPEGHDecCtx *ctx = gf_filter_get_udta(filter);
	if (ctx->codec)
		mpeghdecoder_destroy(ctx->codec);
	ctx->codec = NULL;
}

/* A plain number, no '|' list: with one, GPAC would read the default as an
   index into the list, and the filter would receive 0. Checked in
   configure_pid. */
#define OFFS(_n) #_n, offsetof(MPEGHDecCtx, _n)
static GF_FilterArgs MPEGHDArgs[] =
	{
		{OFFS(cicp_idx), "target loudspeaker layout, as a CICP index (2: stereo, 6: 5.1, 12: 7.1+4...)", GF_PROP_UINT, "2", NULL, 0},
		{0}};

static const GF_FilterCapability MPEGHDCaps[] =
	{
		CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_AUDIO),
		CAP_BOOL(GF_CAPS_INPUT_EXCLUDED, GF_PROP_PID_UNFRAMED, GF_TRUE),
		CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_CODECID, GF_CODECID_MPHA),
		CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_CODECID, GF_CODECID_MHAS),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_AUDIO),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_CODECID, GF_CODECID_RAW),
};

GF_FilterRegister MPEGHDRegister = {
	.name = "mpeghdec",
	GF_FS_SET_DESCRIPTION("MPEG-H 3D Audio decoder")
		GF_FS_SET_HELP("This filter decodes MPEG-H 3D Audio (mha1 and mhm1 tracks) with the Fraunhofer MPEG-H decoder and renders the scene to a loudspeaker layout, stereo by default. It takes the pid that isobmff produces and outputs raw 16-bit PCM.")
			.private_size = sizeof(MPEGHDecCtx),
	SETCAPS(MPEGHDCaps),
	.args = MPEGHDArgs,
	.configure_pid = mpegh_dec_configure_pid,
	.finalize = mpegh_dec_finalize,
	.process = mpegh_dec_process,
	.process_event = mpegh_dec_process_event,
	.hint_class_type = GF_FS_CLASS_DECODER};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE mpeghdec_register(GF_FilterSession *session)
{
	return &MPEGHDRegister;
}

#include "filter_register.h"
__attribute__((constructor))
void register_mpeghdec(void) {
    gf_filter_auto_register("mpeghdec", mpeghdec_register);
}
