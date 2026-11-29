/*
===========================================================================
Copyright (C) 1999-2005 Id Software, Inc.

This file is part of Quake III Arena source code.

Quake III Arena source code is free software; you can redistribute it
and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation; either version 2 of the License,
or (at your option) any later version.

Quake III Arena source code is distributed in the hope that it will be
useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Quake III Arena source code; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
===========================================================================
*/
// cl_main.c  -- client main loop

#include "client.h"
#include "../qcommon/content.h"
#include "../qcommon/identity.h"
#include <limits.h>

#include "../sys/sys_local.h"
#include "../sys/sys_loadlib.h"

#ifdef USE_MUMBLE
#include "libmumblelink.h"
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

#ifdef USE_MUMBLE
cvar_t	*cl_useMumble;
cvar_t	*cl_mumbleScale;
#endif

// masters that only the client asks, in globalservers 0
#define MAX_EXTRA_MASTERS	8
static cvar_t	*cl_masters;

#ifdef USE_VOIP
cvar_t	*cl_voipUseVAD;
cvar_t	*cl_voipVADThreshold;
cvar_t	*cl_voipSend;
cvar_t	*cl_voipSendTarget;
cvar_t	*cl_voipGainDuringCapture;
cvar_t	*cl_voipCaptureMult;
cvar_t	*cl_voipShowMeter;
cvar_t	*cl_voipProtocol;
cvar_t	*cl_voip;
#endif

#ifdef USE_RENDERER_DLOPEN
cvar_t	*cl_renderer;
#endif

cvar_t	*cl_nodelta;
cvar_t	*cl_recentServers;
cvar_t	*cl_debugMove;

cvar_t	*cl_noprint;
#ifdef UPDATE_SERVER_NAME
cvar_t	*cl_motd;
#endif

cvar_t	*rcon_client_password;
cvar_t	*rconAddress;

cvar_t	*cl_timeout;
cvar_t	*cl_maxpackets;
cvar_t	*cl_packetdup;
cvar_t	*cl_timeNudge;
cvar_t	*cl_showTimeDelta;
cvar_t	*cl_freezeDemo;

cvar_t	*cl_shownet;
cvar_t	*cl_showSend;
static cvar_t	*cl_movesByFrame;
cvar_t	*cl_timedemo;
cvar_t	*cl_timedemoLog;
cvar_t	*cl_autoRecordDemo;
cvar_t	*cl_webCentral;
cvar_t	*cl_aviFrameRate;
cvar_t	*cl_aviMotionJpeg;
cvar_t	*cl_forceavidemo;

cvar_t	*cl_freelook;
cvar_t	*cl_sensitivity;

cvar_t	*cl_mouseAccel;
cvar_t	*cl_mouseAccelOffset;
cvar_t	*cl_mouseAccelStyle;
cvar_t	*cl_mouseAccelLimit;
cvar_t	*cl_showMouseRate;

cvar_t	*m_pitch;
cvar_t	*m_yaw;
cvar_t	*m_forward;
cvar_t	*m_side;
cvar_t	*m_filter;

cvar_t	*j_pitch;
cvar_t	*j_yaw;
cvar_t	*j_forward;
cvar_t	*j_side;
cvar_t	*j_up;
cvar_t	*j_pitch_axis;
cvar_t	*j_yaw_axis;
cvar_t	*j_forward_axis;
cvar_t	*j_side_axis;
cvar_t	*j_up_axis;

cvar_t	*cl_activeAction;

cvar_t	*cl_motdString;

cvar_t	*cl_allowDownload;
cvar_t	*cl_autoReconnect;
cvar_t	*cl_conXOffset;
cvar_t	*cl_inGameVideo;

cvar_t	*cl_serverStatusResendTime;

cvar_t	*cl_lanForcePackets;

cvar_t	*cl_guidServerUniq;

cvar_t	*cl_consoleKeys;

cvar_t	*cl_rate;

clientActive_t		cl;
clientConnection_t	clc;
clientStatic_t		cls;
vm_t				*cgvm;

// the address reconnect goes back to, as read and printed again, never the
// words connect was given, which reconnect would run as commands of their
// own (CL_Reconnect_f); and whether restricted text ran the connect, a
// record of where it came from: the reconnect runs with its own rights, the
// player's own in the player's buffer, which game code can't hold up
static char			cl_reconnectAddress[MAX_OSPATH];
static qboolean		cl_reconnectRestricted;
// the key reconnect's address must prove, as the join that found it did
// (CL_ExtConnect's expected fingerprint), or "" for any
static char			cl_reconnectExpected[IDENT_FINGERPRINT_SIZE];
// how long a reconnect that wants a key waits for a server proving it, as
// a join waits for its server (join.c's JOIN_GIVE_UP_MS)
#define RECONNECT_KEYED_MSEC	10000
// how often game code's reconnect may run the saved rejoin, so it can't
// keep a rendezvous looking codes up
#define RECONNECT_RESTRICTED_MSEC	5000
// connects begun and stopped (CL_ExtConnectGeneration)
static int			cl_connectGeneration;
// cls.realtime as the last connect began
static int			cl_connectedAt;
char				cl_oldGame[MAX_QPATH];
qboolean			cl_oldGameSet;

// Structure containing functions exported from refresh DLL
refexport_t	re;
#ifdef USE_RENDERER_DLOPEN
static void	*rendererLib = NULL;
#endif

ping_t	cl_pinglist[MAX_PINGREQUESTS];

typedef struct serverStatus_s
{
	char string[BIG_INFO_STRING];
	netadr_t address;
	int time, startTime;
	qboolean pending;
	qboolean print;
	qboolean retrieved;
} serverStatus_t;

serverStatus_t cl_serverStatusList[MAX_SERVERSTATUSREQUESTS];

#if defined __USEA3D && defined __A3D_GEOM
	void hA3Dg_ExportRenderGeom (refexport_t *incoming_re);
#endif

static int noGameRestart = qfalse;

extern void SV_BotFrame( int time );
void CL_CheckForResend( void );
static void CL_SessionResend( void );
static void CL_SessionForget( void );
// CL_SessionAnswer's copy of the handshake, read on before it's kept
static noiseHandshake_t	cl_sessionCopy;
static qboolean CL_SecretWithheld( const char *text, char *rewritten, int size );
static qboolean CL_RememberKey( const char *name, const char *address, const byte key[IDENT_KEY_SIZE] );
void CL_ShowIP_f(void);
void CL_ServerStatus_f(void);
void CL_ServerStatusResponse( netadr_t from, msg_t *msg );

/*
===============
CL_CDDialog

Called by Com_Error when a cd is needed
===============
*/
void CL_CDDialog( void ) {
	cls.cddialog = qtrue;	// start it next frame
}

#ifdef USE_MUMBLE
static
void CL_UpdateMumble(void)
{
	vec3_t pos, forward, up;
	float scale = cl_mumbleScale->value;
	float tmp;
	
	if(!cl_useMumble->integer)
		return;

	// !!! FIXME: not sure if this is even close to correct.
	AngleVectors( cl.snap.ps.viewangles, forward, NULL, up);

	pos[0] = cl.snap.ps.origin[0] * scale;
	pos[1] = cl.snap.ps.origin[2] * scale;
	pos[2] = cl.snap.ps.origin[1] * scale;

	tmp = forward[1];
	forward[1] = forward[2];
	forward[2] = tmp;

	tmp = up[1];
	up[1] = up[2];
	up[2] = tmp;

	if(cl_useMumble->integer > 1) {
		fprintf(stderr, "%f %f %f, %f %f %f, %f %f %f\n",
			pos[0], pos[1], pos[2],
			forward[0], forward[1], forward[2],
			up[0], up[1], up[2]);
	}

	mumble_update_coordinates(pos, forward, up);
}
#endif


#ifdef USE_VOIP
static
void CL_UpdateVoipIgnore(const char *idstr, qboolean ignore)
{
	if ((*idstr >= '0') && (*idstr <= '9')) {
		const int id = atoi(idstr);
		if ((id >= 0) && (id < MAX_CLIENTS)) {
			clc.voipIgnore[id] = ignore;
			CL_AddReliableCommand(va("voip %s %d",
			                         ignore ? "ignore" : "unignore", id), qfalse);
			Com_Printf("VoIP: %s ignoring player #%d\n",
			            ignore ? "Now" : "No longer", id);
			return;
		}
	}
	Com_Printf("VoIP: invalid player ID#\n");
}

static
void CL_UpdateVoipGain(const char *idstr, float gain)
{
	if ((*idstr >= '0') && (*idstr <= '9')) {
		const int id = atoi(idstr);
		if (gain < 0.0f)
			gain = 0.0f;
		if ((id >= 0) && (id < MAX_CLIENTS)) {
			clc.voipGain[id] = gain;
			Com_Printf("VoIP: player #%d gain now set to %f\n", id, gain);
		}
	}
}

void CL_Voip_f( void )
{
	const char *cmd = Cmd_Argv(1);
	const char *reason = NULL;

	if (clc.state != CA_ACTIVE)
		reason = "Not connected to a server";
	else if (!clc.voipCodecInitialized)
		reason = "Voip codec not initialized";
	else if (!clc.voipEnabled)
		reason = "Server doesn't support VoIP";
	// the server's game type, as its serverinfo gives the map's: not this
	// client's own g_gametype, nor a change waiting for the next map
	else if (!clc.demoplaying && (atoi( Info_ValueForKey( cl.gameState.stringData
		+ cl.gameState.stringOffsets[CS_SERVERINFO], "g_gametype" ) ) == GT_SINGLE_PLAYER
		|| Cvar_VariableValue("ui_singlePlayerActive")))
		reason = "running in single-player mode";

	if (reason != NULL) {
		Com_Printf("VoIP: command ignored: %s\n", reason);
		return;
	}

	if (strcmp(cmd, "ignore") == 0) {
		CL_UpdateVoipIgnore(Cmd_Argv(2), qtrue);
	} else if (strcmp(cmd, "unignore") == 0) {
		CL_UpdateVoipIgnore(Cmd_Argv(2), qfalse);
	} else if (strcmp(cmd, "gain") == 0) {
		if (Cmd_Argc() > 3) {
			CL_UpdateVoipGain(Cmd_Argv(2), atof(Cmd_Argv(3)));
		} else if (Q_isanumber(Cmd_Argv(2))) {
			int id = atoi(Cmd_Argv(2));
			if (id >= 0 && id < MAX_CLIENTS) {
				Com_Printf("VoIP: current gain for player #%d "
					"is %f\n", id, clc.voipGain[id]);
			} else {
				Com_Printf("VoIP: invalid player ID#\n");
			}
		} else {
			Com_Printf("usage: voip gain <playerID#> [value]\n");
		}
	} else if (strcmp(cmd, "muteall") == 0) {
		Com_Printf("VoIP: muting incoming voice\n");
		CL_AddReliableCommand("voip muteall", qfalse);
		clc.voipMuteAll = qtrue;
	} else if (strcmp(cmd, "unmuteall") == 0) {
		Com_Printf("VoIP: unmuting incoming voice\n");
		CL_AddReliableCommand("voip unmuteall", qfalse);
		clc.voipMuteAll = qfalse;
	} else {
		Com_Printf("usage: voip [un]ignore <playerID#>\n"
		           "       voip [un]muteall\n"
		           "       voip gain <playerID#> [value]\n");
	}
}


static
void CL_VoipNewGeneration(void)
{
	// don't have a zero generation so new clients won't match, and don't
	//  wrap to negative so MSG_ReadLong() doesn't "fail."
	clc.voipOutgoingGeneration++;
	if (clc.voipOutgoingGeneration <= 0)
		clc.voipOutgoingGeneration = 1;
	clc.voipPower = 0.0f;
	clc.voipOutgoingSequence = 0;

	opus_encoder_ctl(clc.opusEncoder, OPUS_RESET_STATE);
}

/*
===============
CL_VoipParseTargets

sets clc.voipTargets according to cl_voipSendTarget
Generally we don't want who's listening to change during a transmission,
so this is only called when the key is first pressed
===============
*/
void CL_VoipParseTargets(void)
{
	const char *target = cl_voipSendTarget->string;
	char *end;
	int val;

	Com_Memset(clc.voipTargets, 0, sizeof(clc.voipTargets));
	clc.voipFlags &= ~VOIP_SPATIAL;

	while(target)
	{
		while(*target == ',' || *target == ' ')
			target++;

		if(!*target)
			break;
		
		if(isdigit(*target))
		{
			val = strtol(target, &end, 10);
			target = end;
		}
		else
		{
			if(!Q_stricmpn(target, "all", 3))
			{
				Com_Memset(clc.voipTargets, ~0, sizeof(clc.voipTargets));
				return;
			}
			if(!Q_stricmpn(target, "spatial", 7))
			{
				clc.voipFlags |= VOIP_SPATIAL;
				target += 7;
				continue;
			}
			else
			{
				if(!Q_stricmpn(target, "attacker", 8))
				{
					val = VM_Call(cgvm, CG_LAST_ATTACKER);
					target += 8;
				}
				else if(!Q_stricmpn(target, "crosshair", 9))
				{
					val = VM_Call(cgvm, CG_CROSSHAIR_PLAYER);
					target += 9;
				}
				else
				{
					while(*target && *target != ',' && *target != ' ')
						target++;

					continue;
				}

				if(val < 0)
					continue;
			}
		}

		if(val < 0 || val >= MAX_CLIENTS)
		{
			Com_Printf(S_COLOR_YELLOW "WARNING: VoIP "
				   "target %d is not a valid client "
				   "number\n", val);

			continue;
		}

		clc.voipTargets[val / 8] |= 1 << (val % 8);
	}
}

/*
===============
CL_VoipOn

Whether VoIP is on: the player wants it, and the data rate allows it.
If your data rate is too low, you'll get Connection Interrupted warnings
when VoIP packets arrive, even if you have a broadband connection. This
might work on rates lower than 25000, but for safety's sake, we'll just
demand it. The player's cl_voip is left as they chose it, so raising the
rate turns VoIP back on
===============
*/
qboolean CL_VoipOn( void ) {
	return cl_voip->integer && cl_rate->integer >= 25000;
}

/*
===============
CL_CaptureVoip

Record more audio from the hardware if required and encode it into Opus
 data for later transmission.
===============
*/
static
void CL_CaptureVoip(void)
{
	const float audioMult = cl_voipCaptureMult->value;
	const qboolean useVad = (cl_voipUseVAD->integer != 0);
	qboolean initialFrame = qfalse;
	qboolean finalFrame = qfalse;

#if USE_MUMBLE
	// if we're using Mumble, don't try to handle VoIP transmission ourselves.
	if (cl_useMumble->integer)
		return;
#endif

	if (cl_voip->modified || cl_rate->modified) {
		if (cl_voip->integer && !CL_VoipOn()) {
			Com_Printf(S_COLOR_YELLOW "Your network rate is too slow for VoIP.\n");
			Com_Printf("Set 'Data Rate' to 'LAN/Cable/xDSL' in 'Setup/System/Network'.\n");
			Com_Printf("Until then, VoIP is disabled.\n");
		}
		Cvar_Set("cl_voipProtocol", CL_VoipOn() ? "opus" : "");
		cl_voip->modified = qfalse;
		cl_rate->modified = qfalse;
	}

	if (!clc.voipCodecInitialized)
		return;  // just in case this gets called at a bad time.

	if (clc.voipOutgoingDataSize > 0)
		return;  // packet is pending transmission, don't record more yet.

	if (cl_voipUseVAD->modified) {
		Cvar_Set("cl_voipSend", (useVad) ? "1" : "0");
		cl_voipUseVAD->modified = qfalse;
	}

	if ((useVad) && (!cl_voipSend->integer))
		Cvar_Set("cl_voipSend", "1");  // lots of things reset this.

	if (cl_voipSend->modified) {
		qboolean dontCapture = qfalse;
		if (clc.state != CA_ACTIVE)
			dontCapture = qtrue;  // not connected to a server.
		else if (!clc.voipEnabled)
			dontCapture = qtrue;  // server doesn't support VoIP.
		else if (clc.demoplaying)
			dontCapture = qtrue;  // playing back a demo.
		else if ( !CL_VoipOn() )
			dontCapture = qtrue;  // client has VoIP support disabled.
		else if ( audioMult == 0.0f )
			dontCapture = qtrue;  // basically silenced incoming audio.

		cl_voipSend->modified = qfalse;

		if(dontCapture)
		{
			Cvar_Set("cl_voipSend", "0");
			return;
		}

		if (cl_voipSend->integer) {
			initialFrame = qtrue;
		} else {
			finalFrame = qtrue;
		}
	}

	// try to get more audio data from the sound card...

	if (initialFrame) {
		S_MasterGain(Com_Clamp(0.0f, 1.0f, cl_voipGainDuringCapture->value));
		S_StartCapture();
		CL_VoipNewGeneration();
		CL_VoipParseTargets();
	}

	if ((cl_voipSend->integer) || (finalFrame)) { // user wants to capture audio?
		int samples = S_AvailableCaptureSamples();
		const int packetSamples = (finalFrame) ? VOIP_MAX_FRAME_SAMPLES : VOIP_MAX_PACKET_SAMPLES;

		// enough data buffered in audio hardware to process yet?
		if (samples >= packetSamples) {
			// audio capture is always MONO16.
			static int16_t sampbuffer[VOIP_MAX_PACKET_SAMPLES];
			float voipPower = 0.0f;
			int voipFrames;
			int i, bytes;

			if (samples > VOIP_MAX_PACKET_SAMPLES)
				samples = VOIP_MAX_PACKET_SAMPLES;

			// !!! FIXME: maybe separate recording from encoding, so voipPower
			// !!! FIXME:  updates faster than 4Hz?

			samples -= samples % VOIP_MAX_FRAME_SAMPLES;
			if (samples != 120 && samples != 240 && samples != 480 && samples != 960 && samples != 1920 && samples != 2880 ) {
				Com_Printf("Voip: bad number of samples %d\n", samples);
				return;
			}
			voipFrames = samples / VOIP_MAX_FRAME_SAMPLES;

			S_Capture(samples, (byte *) sampbuffer);  // grab from audio card.

			// check the "power" of this packet...
			for (i = 0; i < samples; i++) {
				const float flsamp = (float) sampbuffer[i];
				const float s = fabs(flsamp);
				voipPower += s * s;
				sampbuffer[i] = (int16_t) ((flsamp) * audioMult);
			}

			// encode raw audio samples into Opus data...
			bytes = opus_encode(clc.opusEncoder, sampbuffer, samples,
									(unsigned char *) clc.voipOutgoingData,
									sizeof (clc.voipOutgoingData));
			if ( bytes <= 0 ) {
				Com_DPrintf("VoIP: Error encoding %d samples\n", samples);
				bytes = 0;
			}

			clc.voipPower = (voipPower / (32768.0f * 32768.0f *
			                 ((float) samples))) * 100.0f;

			if ((useVad) && (clc.voipPower < cl_voipVADThreshold->value)) {
				CL_VoipNewGeneration();  // no "talk" for at least 1/4 second.
			} else {
				clc.voipOutgoingDataSize = bytes;
				clc.voipOutgoingDataFrames = voipFrames;

				Com_DPrintf("VoIP: Send %d frames, %d bytes, %f power\n",
				            voipFrames, bytes, clc.voipPower);

				#if 0
				static FILE *encio = NULL;
				if (encio == NULL) encio = fopen("voip-outgoing-encoded.bin", "wb");
				if (encio != NULL) { fwrite(clc.voipOutgoingData, bytes, 1, encio); fflush(encio); }
				static FILE *decio = NULL;
				if (decio == NULL) decio = fopen("voip-outgoing-decoded.bin", "wb");
				if (decio != NULL) { fwrite(sampbuffer, voipFrames * VOIP_MAX_FRAME_SAMPLES * 2, 1, decio); fflush(decio); }
				#endif
			}
		}
	}

	// User requested we stop recording, and we've now processed the last of
	//  any previously-buffered data. Pause the capture device, etc.
	if (finalFrame) {
		S_StopCapture();
		S_MasterGain(1.0f);
		clc.voipPower = 0.0f;  // force this value so it doesn't linger.
	}
}
#endif

/*
=======================================================================

CLIENT RELIABLE COMMAND COMMUNICATION

=======================================================================
*/

/*
======================
CL_AddReliableCommand

The given command will be transmitted to the server, and is guaranteed to
not have future usercmd_t executed before it is executed
======================
*/
void CL_AddReliableCommand(const char *cmd, qboolean isDisconnectCmd)
{
	int unacknowledged = clc.reliableSequence - clc.reliableAcknowledge;
	char	rewritten[MAX_STRING_CHARS] = "";

	// a secret goes only where the session lets it, whoever sends it: the
	// console, a chat line or game code (CL_SecretWithheld)
	if ( !isDisconnectCmd && CL_SecretWithheld( cmd, rewritten, sizeof( rewritten ) ) ) {
		return;
	}
	if ( rewritten[0] ) {
		cmd = rewritten;
	}
	
	// if we would be losing an old command that hasn't been acknowledged,
	// we must drop the connection
	// also leave one slot open for the disconnect command in this case.
	
	if ((isDisconnectCmd && unacknowledged > MAX_RELIABLE_COMMANDS) ||
	    (!isDisconnectCmd && unacknowledged >= MAX_RELIABLE_COMMANDS))
	{
		if(com_errorEntered)
			return;
		else
			Com_Error(ERR_DROP, "Client command overflow");
	}

	Q_strncpyz(clc.reliableCommands[++clc.reliableSequence & (MAX_RELIABLE_COMMANDS - 1)],
		   cmd, sizeof(*clc.reliableCommands));
}

/*
=======================================================================

CLIENT SIDE DEMO RECORDING

=======================================================================
*/

/*
====================
CL_WriteDemoMessage

Dumps the current net message, prefixed by the length
====================
*/

void CL_WriteDemoMessage ( msg_t *msg, int headerBytes ) {
	int		len, swlen;

	// write the packet sequence
	len = clc.serverMessageSequence;
	swlen = LittleLong( len );
	FS_Write (&swlen, 4, clc.demofile);
	// skip the packet sequencing information
	len = msg->cursize - headerBytes;
	swlen = LittleLong(len);
	FS_Write (&swlen, 4, clc.demofile);
	FS_Write ( msg->data + headerBytes, len, clc.demofile );
}


/*
====================
CL_StopRecording_f

stop recording a demo
====================
*/
void CL_StopRecord_f( void ) {
	int		len;

	if ( !clc.demorecording ) {
		Com_Printf ("Not recording a demo.\n");
		return;
	}

	// finish up
	len = -1;
	FS_Write (&len, 4, clc.demofile);
	FS_Write (&len, 4, clc.demofile);
	FS_FCloseFile (clc.demofile);
	clc.demofile = 0;
	clc.demorecording = qfalse;
	clc.spDemoRecording = qfalse;
	Com_Printf ("Stopped demo.\n");
}

/* 
================== 
CL_DemoFilename
================== 
*/  
void CL_DemoFilename( int number, char *fileName, int fileNameSize ) {
	int		a,b,c,d;

	if(number < 0 || number > 9999)
		number = 9999;

	a = number / 1000;
	number -= a*1000;
	b = number / 100;
	number -= b*100;
	c = number / 10;
	number -= c*10;
	d = number;

	Com_sprintf( fileName, fileNameSize, "demo%i%i%i%i"
		, a, b, c, d );
}

/*
====================
CL_Record_f

record <demoname>

Begins recording a demo from the current position
====================
*/
static char		demoName[MAX_QPATH];	// compiler bug workaround
void CL_Record_f( void ) {
	char		name[MAX_OSPATH];
	byte		bufData[MAX_MSGLEN];
	msg_t	buf;
	int			i;
	int			len;
	entityState_t	*ent;
	entityState_t	nullstate;
	char		*s;

	if ( Cmd_Argc() > 2 ) {
		Com_Printf ("record <demoname>\n");
		return;
	}

	if ( clc.demorecording ) {
		if (!clc.spDemoRecording) {
			Com_Printf ("Already recording.\n");
		}
		return;
	}

	if ( clc.state != CA_ACTIVE ) {
		Com_Printf ("You must be in a level to record.\n");
		return;
	}

  // sync 0 doesn't prevent recording, so not forcing it off .. everyone does g_sync 1 ; record ; g_sync 0 ..
	if ( NET_IsLocalAddress( clc.serverAddress ) &&
		!Cvar_VariableValue( "g_synchronousClients" ) &&
		// Don't nag if we're simply recording everything automatically.
		!cl_autoRecordDemo->integer )
	{
		Com_Printf (S_COLOR_YELLOW "WARNING: You should set 'g_synchronousClients 1' for smoother demo recording\n");
	}

	if ( Cmd_Argc() == 2 ) {
		s = Cmd_Argv(1);
		Q_strncpyz( demoName, s, sizeof( demoName ) );
#ifdef LEGACY_PROTOCOL
		if(clc.compat)
			Com_sprintf(name, sizeof(name), "demos/%s.%s%d", demoName, DEMOEXT, com_legacyprotocol->integer);
		else
#endif
			Com_sprintf(name, sizeof(name), "demos/%s.%s%d", demoName, DEMOEXT, com_protocol->integer);
	} else {
		int		number;

		// scan for a free demo name
		for ( number = 0 ; number <= 9999 ; number++ ) {
			CL_DemoFilename( number, demoName, sizeof( demoName ) );
#ifdef LEGACY_PROTOCOL
			if(clc.compat)
				Com_sprintf(name, sizeof(name), "demos/%s.%s%d", demoName, DEMOEXT, com_legacyprotocol->integer);
			else
#endif
				Com_sprintf(name, sizeof(name), "demos/%s.%s%d", demoName, DEMOEXT, com_protocol->integer);

			if (!FS_FileExists_HomeData(name))
				break;	// file doesn't exist
		}
	}

	// open the demo file

	Com_Printf ("recording to %s.\n", name);
	clc.demofile = FS_FOpenFileWrite_HomeData( name );
	if ( !clc.demofile ) {
		Com_Printf ("ERROR: couldn't open.\n");
		return;
	}
	clc.demorecording = qtrue;
	if (Cvar_VariableValue("ui_recordSPDemo")) {
	  clc.spDemoRecording = qtrue;
	} else {
	  clc.spDemoRecording = qfalse;
	}

	Q_strncpyz( clc.demoName, demoName, sizeof( clc.demoName ) );

	// don't start saving messages until a non-delta compressed message is received
	clc.demowaiting = qtrue;

	// write out the gamestate message
	MSG_Init (&buf, bufData, sizeof(bufData));
	MSG_Bitstream(&buf);

	// NOTE, MRE: all server->client messages now acknowledge
	MSG_WriteLong( &buf, clc.reliableSequence );

	MSG_WriteByte (&buf, svc_gamestate);
	MSG_WriteLong (&buf, clc.serverCommandSequence );

	// configstrings
	for ( i = 0 ; i < MAX_CONFIGSTRINGS ; i++ ) {
		if ( !cl.gameState.stringOffsets[i] ) {
			continue;
		}
		s = cl.gameState.stringData + cl.gameState.stringOffsets[i];
		MSG_WriteByte (&buf, svc_configstring);
		MSG_WriteShort (&buf, i);
		MSG_WriteBigString (&buf, s);
	}

	// baselines
	Com_Memset (&nullstate, 0, sizeof(nullstate));
	for ( i = 0; i < MAX_GENTITIES ; i++ ) {
		ent = &cl.entityBaselines[i];
		if ( !ent->number ) {
			continue;
		}
		MSG_WriteByte (&buf, svc_baseline);		
		MSG_WriteDeltaEntity (&buf, &nullstate, ent, qtrue );
	}

	MSG_WriteByte( &buf, svc_EOF );
	
	// finished writing the gamestate stuff

	// write the client num
	MSG_WriteLong(&buf, clc.clientNum);
	// write the checksum feed
	MSG_WriteLong(&buf, clc.checksumFeed);

	// finished writing the client packet
	MSG_WriteByte( &buf, svc_EOF );

	// write it to the demo file
	len = LittleLong( clc.serverMessageSequence - 1 );
	FS_Write (&len, 4, clc.demofile);

	len = LittleLong (buf.cursize);
	FS_Write (&len, 4, clc.demofile);
	FS_Write (buf.data, buf.cursize, clc.demofile);

	// the rest of the demo file will be copied from net messages
}

/*
=======================================================================

CLIENT SIDE DEMO PLAYBACK

=======================================================================
*/

/*
=================
CL_DemoFrameDurationSDev
=================
*/
static float CL_DemoFrameDurationSDev( void )
{
	int i;
	int numFrames;
	float mean = 0.0f;
	float variance = 0.0f;

	if( ( clc.timeDemoFrames - 1 ) > MAX_TIMEDEMO_DURATIONS )
		numFrames = MAX_TIMEDEMO_DURATIONS;
	else
		numFrames = clc.timeDemoFrames - 1;

	for( i = 0; i < numFrames; i++ )
		mean += clc.timeDemoDurations[ i ];
	mean /= numFrames;

	for( i = 0; i < numFrames; i++ )
	{
		float x = clc.timeDemoDurations[ i ];

		variance += ( ( x - mean ) * ( x - mean ) );
	}
	variance /= numFrames;

	return sqrt( variance );
}

/*
=================
CL_DemoCompleted
=================
*/
void CL_DemoCompleted( void )
{
	char buffer[ MAX_STRING_CHARS ];

	if( cl_timedemo && cl_timedemo->integer )
	{
		int	time;
		
		time = Sys_Milliseconds() - clc.timeDemoStart;
		if( time > 0 )
		{
			// Millisecond times are frame durations:
			// minimum/average/maximum/std deviation
			Com_sprintf( buffer, sizeof( buffer ),
					"%i frames %3.1f seconds %3.1f fps %d.0/%.1f/%d.0/%.1f ms\n",
					clc.timeDemoFrames,
					time/1000.0,
					clc.timeDemoFrames*1000.0 / time,
					clc.timeDemoMinDuration,
					time / (float)clc.timeDemoFrames,
					clc.timeDemoMaxDuration,
					CL_DemoFrameDurationSDev( ) );
			Com_Printf( "%s", buffer );

			// Write a log of all the frame durations
			if( cl_timedemoLog && strlen( cl_timedemoLog->string ) > 0 )
			{
				int i;
				int numFrames;
				fileHandle_t f;

				if( ( clc.timeDemoFrames - 1 ) > MAX_TIMEDEMO_DURATIONS )
					numFrames = MAX_TIMEDEMO_DURATIONS;
				else
					numFrames = clc.timeDemoFrames - 1;

				f = FS_FOpenFileWrite_HomeData( cl_timedemoLog->string );
				if( f )
				{
					FS_Printf( f, "# %s", buffer );

					for( i = 0; i < numFrames; i++ )
						FS_Printf( f, "%d\n", clc.timeDemoDurations[ i ] );

					FS_FCloseFile( f );
					Com_Printf( "%s written\n", cl_timedemoLog->string );
				}
				else
				{
					Com_Printf( "Couldn't open %s for writing\n",
							cl_timedemoLog->string );
				}
			}
		}
	}

	CL_Disconnect( qtrue );
	CL_NextDemo();
}

/*
=================
CL_ReadDemoMessage
=================
*/
void CL_ReadDemoMessage( void ) {
	int			r;
	msg_t		buf;
	byte		bufData[ MAX_MSGLEN ];
	int			s;

	if ( !clc.demofile ) {
		CL_DemoCompleted ();
		return;
	}

	// get the sequence number
	r = FS_Read( &s, 4, clc.demofile);
	if ( r != 4 ) {
		CL_DemoCompleted ();
		return;
	}
	clc.serverMessageSequence = LittleLong( s );

	// init the message
	MSG_Init( &buf, bufData, sizeof( bufData ) );

	// get the length
	r = FS_Read (&buf.cursize, 4, clc.demofile);
	if ( r != 4 ) {
		CL_DemoCompleted ();
		return;
	}
	buf.cursize = LittleLong( buf.cursize );
	if ( buf.cursize == -1 ) {
		CL_DemoCompleted ();
		return;
	}
	// FS_Read would take a negative length as all the rest of the file
	if ( buf.cursize < 0 || buf.cursize > buf.maxsize ) {
		Com_Error (ERR_DROP, "CL_ReadDemoMessage: demoMsglen %i is out of range", buf.cursize);
	}
	r = FS_Read( buf.data, buf.cursize, clc.demofile );
	if ( r != buf.cursize ) {
		Com_Printf( "Demo file was truncated.\n");
		CL_DemoCompleted ();
		return;
	}

	clc.lastPacketTime = cls.realtime;
	buf.readcount = 0;
	CL_ParseServerMessage( &buf );
}

/*
====================
CL_WalkDemoExt
====================
*/
static int CL_WalkDemoExt(char *arg, char *name, int *demofile)
{
	int i = 0;
	*demofile = 0;

#ifdef LEGACY_PROTOCOL
	if(com_legacyprotocol->integer > 0)
	{
		Com_sprintf(name, MAX_OSPATH, "demos/%s.%s%d", arg, DEMOEXT, com_legacyprotocol->integer);
		FS_FOpenFileRead(name, demofile, qtrue);
		
		if (*demofile)
		{
			Com_Printf("Demo file: %s\n", name);
			return com_legacyprotocol->integer;
		}
	}
	
	if(com_protocol->integer != com_legacyprotocol->integer)
#endif
	{
		Com_sprintf(name, MAX_OSPATH, "demos/%s.%s%d", arg, DEMOEXT, com_protocol->integer);
		FS_FOpenFileRead(name, demofile, qtrue);

		if (*demofile)
		{
			Com_Printf("Demo file: %s\n", name);
			return com_protocol->integer;
		}
	}

	Com_Printf("Not found: %s\n", name);

	while(demo_protocols[i])
	{
#ifdef LEGACY_PROTOCOL
		if(demo_protocols[i] == com_legacyprotocol->integer)
			continue;
#endif
		if(demo_protocols[i] == com_protocol->integer)
			continue;
	
		Com_sprintf (name, MAX_OSPATH, "demos/%s.%s%d", arg, DEMOEXT, demo_protocols[i]);
		FS_FOpenFileRead( name, demofile, qtrue );
		if (*demofile)
		{
			Com_Printf("Demo file: %s\n", name);

			return demo_protocols[i];
		}
		else
			Com_Printf("Not found: %s\n", name);
		i++;
	}
	
	return -1;
}

/*
====================
CL_CompleteDemoName
====================
*/
static void CL_CompleteDemoName( char *args, int argNum )
{
	if( argNum == 2 )
	{
		char demoFilter[ 16 ];

		Com_sprintf( demoFilter, sizeof(demoFilter), "*.%s*", DEMOEXT );
		Field_CompleteFilename( "demos", "", demoFilter, qfalse, qtrue );
	}
}

// an error ended a demo, whose list goes on at the next frame; and the demos
// in a row an error has ended, whose nextdemo ran all the same
#define	MAX_DEMO_ERRORS	3
static qboolean	demoErrorPending;
static int		demoErrors;

/*
====================
CL_PlayDemo_f

demo <demoname>

====================
*/
void CL_PlayDemo_f( void ) {
	char		name[MAX_OSPATH];
	char		arg[MAX_OSPATH];
	char		*ext_test;
	int			protocol, i;
	char		retry[MAX_OSPATH];

	if (Cmd_Argc() != 2) {
		Com_Printf ("demo <demoname>\n");
		return;
	}

	// open the demo file
	Q_strncpyz( arg, Cmd_Argv(1), sizeof( arg ) );

	cls.reconnect.active = qfalse;
	CL_Disconnect( qtrue );

	// make sure a local server is killed now, before the demo's gamestate
	// starts cgame: it would see sv_running, and the server's level would
	// stay on the hunk under the demo
	// 2 means don't force disconnect of local client
	Cvar_Set( "sv_killserver", "2" );
	SV_Frame( 0 );

	// from here, so an error opening it ends it as one (CL_NextDemoAfterError)
	clc.demoplaying = qtrue;

	// check for an extension .DEMOEXT_?? (?? is protocol)
	ext_test = strrchr(arg, '.');
	
	if(ext_test && !Q_stricmpn(ext_test + 1, DEMOEXT, ARRAY_LEN(DEMOEXT) - 1))
	{
		protocol = atoi(ext_test + ARRAY_LEN(DEMOEXT));

		for(i = 0; demo_protocols[i]; i++)
		{
			if(demo_protocols[i] == protocol)
				break;
		}

		if(demo_protocols[i] || protocol == com_protocol->integer
#ifdef LEGACY_PROTOCOL
		   || protocol == com_legacyprotocol->integer
#endif
		  )
		{
			Com_sprintf(name, sizeof(name), "demos/%s", arg);
			FS_FOpenFileRead(name, &clc.demofile, qtrue);
		}
		else
		{
			int len;

			Com_Printf("Protocol %d not supported for demos\n", protocol);
			len = ext_test - arg;

			if(len >= ARRAY_LEN(retry))
				len = ARRAY_LEN(retry) - 1;

			Q_strncpyz(retry, arg, len + 1);
			retry[len] = '\0';
			protocol = CL_WalkDemoExt(retry, name, &clc.demofile);
		}
	}
	else
		protocol = CL_WalkDemoExt(arg, name, &clc.demofile);
	
	if (!clc.demofile) {
		Com_Error( ERR_DROP, "couldn't open %s", name);
		return;
	}
	Q_strncpyz( clc.demoName, arg, sizeof( clc.demoName ) );

	Con_Close();

	clc.state = CA_CONNECTED;
	Q_strncpyz( clc.servername, arg, sizeof( clc.servername ) );

#ifdef LEGACY_PROTOCOL
	if(protocol <= com_legacyprotocol->integer)
		clc.compat = qtrue;
	else
		clc.compat = qfalse;
#endif

	// read demo messages until connected
	while ( clc.state >= CA_CONNECTED && clc.state < CA_PRIMED ) {
		CL_ReadDemoMessage();
	}
	// don't get the first snapshot this frame, to prevent the long
	// time from the gamestate load from messing causing a time skip
	clc.firstDemoFrameSkipped = qfalse;
}


/*
====================
CL_StartDemoLoop

Closing the main menu will restart the demo loop
====================
*/
void CL_StartDemoLoop( void ) {
	// start the demo loop again
	Cbuf_AddText ("d1\n");
	Key_SetCatcher( 0 );
}

/*
==================
CL_QueueNextDemo

If the "nextdemo" cvar is set, adds that command to the buffer, clears it,
and returns qtrue
==================
*/
static qboolean CL_QueueNextDemo( void ) {
	char	v[MAX_STRING_CHARS];
	qboolean	restricted;

	Q_strncpyz( v, Cvar_VariableString ("nextdemo"), sizeof(v) );
	v[MAX_STRING_CHARS-1] = 0;
	Com_DPrintf("CL_NextDemo: %s\n", v );
	if (!v[0]) {
		return qfalse;
	}

	// with the rights of whoever set it
	restricted = Cvar_RunsRestricted( "nextdemo" );
	Cvar_Set ("nextdemo","");
	Cbuf_AddTextRestricted( v, restricted );
	Cbuf_AddTextRestricted( "\n", restricted );
	return qtrue;
}

/*
==================
CL_NextDemo

Called when a demo or cinematic finishes
If the "nextdemo" cvar is set, that command will be issued
==================
*/
void CL_NextDemo( void ) {
	demoErrors = 0;
	if ( CL_QueueNextDemo( ) ) {
		Cbuf_Execute();
	}
}

/*
==================
CL_NextDemoAfterError

Called as Com_Error drops the client, before it disconnects. When an error
(ERR_DROP), or a disconnect the demo recorded (ERR_SERVERDISCONNECT), ended a
demo, or kept one from starting, "nextdemo" goes on as at a demo's end, and
the error is only printed, not shown: a list of demos plays on past one
that's damaged or missing. A disconnect of the player's own (ERR_DISCONNECT:
Escape, or the disconnect command) stops the demo and ends its list.

It goes on at the next frame (CL_ContinueDemos), once the rest of the
commands that started the demo have run: a list sets nextdemo after its
demo command ("demo four; set nextdemo vstr d2"), which a demo that won't
open stops short of.

An error in a demo that played, a second or more after the last, starts
the count of errors in a row afresh: it isn't a list failing a frame
apart, but one whose demos end in a disconnect they recorded, say
==================
*/
void CL_NextDemoAfterError( int code ) {
	static int	lastError;
	int			now = Sys_Milliseconds( );

	demoErrorPending = clc.demoplaying && code != ERR_DISCONNECT;
	if ( !demoErrorPending ) {
		if ( clc.demoplaying ) {
			Cvar_Set( "nextdemo", "" );
		}
		demoErrors = 0;
	} else if ( clc.state == CA_ACTIVE && now - lastError >= 1000 ) {
		demoErrors = 0;
	}
	lastError = now;
}

/*
==================
CL_ContinueDemos

After CL_NextDemoAfterError, runs "nextdemo", if it's set, before the menu
comes up. After MAX_DEMO_ERRORS in a row it stops there: a list going round
demos that all fail would fail a frame apart, and four errors that close
are fatal (Com_Error). CL_NextDemoAfterError restarts the count after a
demo that played
==================
*/
static void CL_ContinueDemos( void ) {
	demoErrorPending = qfalse;
	if ( !Cvar_VariableString( "nextdemo" )[0] ) {
		demoErrors = 0;
		return;
	}
	if ( ++demoErrors >= MAX_DEMO_ERRORS ) {
		Com_Printf( "%i demos in a row ended in an error, so nextdemo stops here\n", demoErrors );
		Cvar_Set( "nextdemo", "" );
		demoErrors = 0;
		return;
	}
	Cvar_Set( "com_errorMessage", "" );
	CL_QueueNextDemo( );
	Cbuf_Execute( );
}


//======================================================================

/*
=====================
CL_ShutdownAll
=====================
*/
void CL_ShutdownAll(qboolean shutdownRef)
{
	if(CL_VideoRecording())
		CL_CloseAVI();

	if(clc.demorecording)
		CL_StopRecord_f();

	// clear sounds
	S_DisableSounds();
	// shutdown CGame
	CL_ShutdownCGame();
	// shutdown UI
	CL_ShutdownUI();

	// shutdown the renderer
	if ( cls.rendererStarted )
		Hooks_RendererStopping( shutdownRef );
	if(shutdownRef)
		CL_ShutdownRef();
	else if(re.Shutdown)
		re.Shutdown(qfalse);		// don't destroy window or context

	cls.uiStarted = qfalse;
	cls.cgameStarted = qfalse;
	cls.rendererStarted = qfalse;
	cls.soundRegistered = qfalse;
}

/*
=================
CL_ClearMemory

Called by Com_GameRestart
=================
*/
void CL_ClearMemory(qboolean shutdownRef)
{
	// shutdown all the client stuff
	CL_ShutdownAll(shutdownRef);

	// if not running a server clear the whole hunk
	if ( !com_sv_running || !com_sv_running->integer ) {
		// clear the whole hunk
		Hunk_Clear();
		// clear collision map data
		CM_ClearMap();
	}
	else {
		// clear all the client data on the hunk
		Hunk_ClearToMark();
	}
}

/*
=================
CL_FlushMemory

Called by CL_MapLoading, CL_Connect_f, CL_PlayDemo_f, and CL_ParseGamestate the only
ways a client gets into a game
Also called by Com_Error
=================
*/
void CL_FlushMemory(void)
{
	CL_ClearMemory(qfalse);
	CL_StartHunkUsers(qfalse);
}

/*
=====================
CL_MapLoading

A local server is starting to load a map, so update the
screen to let the user know about it, then dump all client
memory on the hunk from cgame, ui, and renderer
=====================
*/
void CL_MapLoading( void ) {
	if ( com_dedicated->integer ) {
		clc.state = CA_DISCONNECTED;
		Key_SetCatcher( KEYCATCH_CONSOLE );
		return;
	}

	if ( !com_cl_running->integer ) {
		return;
	}

	// a local game goes back to no server a join found
	cls.rejoin[0] = '\0';

	Con_Close();
	Key_SetCatcher( 0 );

	// if we are already connected to the local host, stay connected
	if ( clc.state >= CA_CONNECTED && !Q_stricmp( clc.servername, "localhost" ) ) {
		clc.state = CA_CONNECTED;		// so the connect screen is drawn
		Com_Memset( cls.updateInfoString, 0, sizeof( cls.updateInfoString ) );
		Com_Memset( clc.serverMessage, 0, sizeof( clc.serverMessage ) );
		Com_Memset( &cl.gameState, 0, sizeof( cl.gameState ) );
		clc.lastPacketSentTime = -9999;
		SCR_UpdateScreen();
	} else {
		// clear nextmap so the cinematic shutdown doesn't execute it
		Cvar_Set( "nextmap", "" );
		CL_Disconnect( qtrue );
		// a connect to this listen server, whose connect goes out below,
		// in this command: begun as any other's (CL_ConnectBegin)
		cl_connectGeneration++;
		cls.connectInMatch = qfalse;
		Hooks_ClientConnecting();
		Q_strncpyz( clc.servername, "localhost", sizeof(clc.servername) );
		clc.state = CA_CHALLENGING;		// so the connect screen is drawn
		Key_SetCatcher( 0 );
		SCR_UpdateScreen();
		clc.connectTime = -RETRANSMIT_TIMEOUT;
		NET_StringToAdr( clc.servername, &clc.serverAddress, NA_UNSPEC);
		// we don't need a challenge on the localhost

		CL_CheckForResend();
	}
}

/*
=====================
CL_ClearState

Called before parsing a gamestate
=====================
*/
void CL_ClearState (void) {

//	S_StopAllSounds();

	Com_Memset( &cl, 0, sizeof( cl ) );
}

/*
====================
CL_UpdateGUID

update cl_guid using QKEY_FILE and optional prefix
====================
*/
static void CL_UpdateGUID( const char *prefix, int prefix_len )
{
	fileHandle_t f;
	int len;

	len = FS_BaseDir_FOpenFileRead( QKEY_FILE, &f );
	FS_FCloseFile( f );

	if( len != QKEY_SIZE ) 
		Cvar_Set( "cl_guid", "" );
	else
		Cvar_Set( "cl_guid", Com_MD5File( QKEY_FILE, QKEY_SIZE,
			prefix, prefix_len ) );
}

static void CL_OldGame(void)
{
	if(cl_oldGameSet)
	{
		// change back to previous fs_game
		cl_oldGameSet = qfalse;
		Cvar_Set2("fs_game", cl_oldGame, qtrue);
		FS_ConditionalRestart(clc.checksumFeed, qfalse);
	}
}

/*
=====================
CL_ClearDownloadName

No file is downloading, as the UI sees it too
=====================
*/
void CL_ClearDownloadName( void ) {
	*clc.downloadTempName = *clc.downloadName = 0;
	Cvar_Set( "cl_downloadName", "" );
}

/*
=====================
CL_Leaving, CL_ErrorLeaving

Why the client is about to leave the server it's on, the first to say it
deciding: the code that ends the game (a refusal, a lost connection, a
wait that gave up or was ended), else the error's kind. The leave is
reported in the next frame, once nothing follows it (CL_ReportLeft)
=====================
*/
static int	cl_leaving = -1;	// extLeft_t, or -1 until something says
static struct {
	qboolean	pending;
	extLeft_t	kind;
	char		reason[MAX_STRING_CHARS];
} cl_left;

static void CL_Leaving( extLeft_t kind ) {
	if ( cl_leaving < 0 ) {
		cl_leaving = kind;
	}
}

void CL_ErrorLeaving( int code ) {
	CL_Leaving( code == ERR_DISCONNECT ? EXT_LEFT_OWN : code == ERR_SERVERDISCONNECT ? EXT_LEFT_DROPPED : EXT_LEFT_ERROR );
}

void CL_LeavingElsewhere( void ) {
	CL_Leaving( EXT_LEFT_ELSEWHERE );
}

// the kinds a server's disconnect may name, by the names the page gets too
void CL_DisconnectKind( const char *kind ) {
	static const extLeft_t	named[] = { EXT_LEFT_KICKED, EXT_LEFT_BANNED, EXT_LEFT_SHUTDOWN };
	int						i;

	if ( !strcmp( kind, DISCONNECT_KIND_RESTART ) ) {
		CL_Leaving( EXT_LEFT_SHUTDOWN );
		return;
	}
	for ( i = 0; i < ARRAY_LEN( named ); i++ ) {
		if ( !strcmp( kind, extLeftNames[named[i]] ) ) {
			CL_Leaving( named[i] );
			break;
		}
	}
}

// a leave now, with the menu's words
static void CL_Left( extLeft_t kind, const char *reason ) {
	cl_left.pending = qtrue;
	cl_left.kind = kind;
	Q_strncpyz( cl_left.reason, reason, sizeof( cl_left.reason ) );
}

/*
=====================
CL_Disconnect

Called when a connection, demo, or cinematic is being terminated.
Goes from a connected state to either a menu state or a console state
Sends a disconnect message to the server
This is also called on Com_Error and Com_Quit, so it shouldn't cause any errors
=====================
*/
void CL_Disconnect( qboolean showMainMenu ) {
	if ( !com_cl_running || !com_cl_running->integer ) {
		return;
	}

	// a server left, or a wait to go back to one ended, or a leave this
	// frame already took (a listen server's shutdown) given its error's
	// kind; never an error at the menu, in a demo or in a cinematic
	if ( ( clc.state >= CA_CONNECTING && clc.state != CA_CINEMATIC && !clc.demoplaying ) ||
		( cl_leaving >= 0 && ( cl_left.pending || cl_leaving == EXT_LEFT_CANCELED ||
		cl_leaving == EXT_LEFT_GAVE_UP_LOST || cl_leaving == EXT_LEFT_GAVE_UP_AWAY ||
		cl_leaving == EXT_LEFT_GAVE_UP_BACK ) ) ) {
		extLeft_t	kind = cl_leaving >= 0 ? (extLeft_t)cl_leaving : EXT_LEFT_OWN;

		CL_Left( kind, kind == EXT_LEFT_OWN ? "" : kind == EXT_LEFT_CANCELED ? cls.reconnect.stopped :
			Cvar_VariableString( "com_errorMessage" ) );
	}
	cl_leaving = -1;
	Content_Cache_SetServer( NULL );
	Content_Cache_SetServerName( NULL );
	// the session's secrets go with the connection
	CL_SessionForget();

	// shutting down the client so enter full screen ui mode
	Cvar_Set("r_uiFullScreen", "1");

	// what ui_speeds sampled in a match or demo, as it ends; one about to
	// begin starts the samples over
	if ( cl_uiSpeeds ) {
		CL_UISpeedsReport( clc.state >= CA_CONNECTING );
	}

	if ( clc.demorecording ) {
		CL_StopRecord_f ();
	}

#ifdef USE_HTTP
	CL_HTTP_CancelDownload();
#endif
	if (clc.download) {
		FS_FCloseFile( clc.download );
		clc.download = 0;
	}
	// classic downloads don't resume, so a part is of no use
	if ( *clc.downloadTempName ) {
		FS_BaseDir_Remove_HomeData( clc.downloadTempName );
	}
	CL_ClearDownloadName();
	// fast ones do: their .parts stay in the content cache
	CL_ContentReset( qtrue );

#ifdef USE_MUMBLE
	if (cl_useMumble->integer && mumble_islinked()) {
		Com_Printf("Mumble: Unlinking from Mumble application\n");
		mumble_unlink();
	}
#endif

#ifdef USE_VOIP
	if (cl_voipSend->integer) {
		int tmp = cl_voipUseVAD->integer;
		cl_voipUseVAD->integer = 0;  // disable this for a moment.
		clc.voipOutgoingDataSize = 0;  // dump any pending VoIP transmission.
		Cvar_Set("cl_voipSend", "0");
		CL_CaptureVoip();  // clean up any state...
		cl_voipUseVAD->integer = tmp;
	}

	if (clc.voipCodecInitialized) {
		int i;
		opus_encoder_destroy(clc.opusEncoder);
		for (i = 0; i < MAX_CLIENTS; i++) {
			opus_decoder_destroy(clc.opusDecoder[i]);
		}
		clc.voipCodecInitialized = qfalse;
	}
	Cmd_RemoveCommand ("voip");
#endif

	if ( clc.demofile ) {
		FS_FCloseFile( clc.demofile );
		clc.demofile = 0;
	}

	if ( uivm && showMainMenu ) {
		VM_Call( uivm, UI_SET_ACTIVE_MENU, UIMENU_NONE );
	}

	SCR_StopCinematic ();
	S_ClearSoundBuffer();

	// send a disconnect message to the server
	// send it a few times in case one is dropped
	if ( clc.state >= CA_CONNECTED ) {
		CL_AddReliableCommand("disconnect", qtrue);
		CL_WritePacket();
		CL_WritePacket();
		CL_WritePacket();
	}
	
	// Remove pure paks
	FS_PureServerSetLoadedPaks("", "");
	FS_PureServerSetReferencedPaks( "", "" );
	// and the map: every map pack is set aside
	FS_SetCurrentMap( NULL );
	
	CL_ClearState ();

	// a transport's connection to the server ends with it
	NET_CloseConnection( clc.serverAddress );

	// wipe the client connection
	// the session's keys with it, once the goodbye is sealed and sent
	Com_Memset( &clc, 0, sizeof( clc ) );

	clc.state = CA_DISCONNECTED;

	// what the server required goes, and the player's own values come back
	Cvar_BeginServerValues();
	Cvar_EndServerValues();

	{
		qboolean	reinitUI = qfalse;

		// unload the remote server's modules and drop any queued restricted
		// commands while the visited layer is still active, so CG_SHUTDOWN /
		// UI_SHUTDOWN cannot write into shared settings after leaving
		if ( *FS_VisitedServer() ) {
			reinitUI = showMainMenu && uivm != NULL;
			CL_ShutdownCGame();
			CL_ShutdownUI();
			Cbuf_ClearRestricted();
			Com_LeaveVisitedServer();
		}

		// allow cheats locally
		Cvar_Set( "sv_cheats", "1" );

		// not connected to a pure server anymore
		cl_connectedToPureServer = qfalse;

#ifdef USE_VOIP
		// not connected to voip server anymore.
		clc.voipEnabled = qfalse;
#endif

		// Stop recording any video
		if( CL_VideoRecording( ) ) {
			// Finish rendering current frame
			SCR_UpdateScreen( );
			CL_CloseAVI( );
		}

		CL_UpdateGUID( NULL, 0 );

		if(!noGameRestart) {
			CL_OldGame();
		} else {
			noGameRestart = qfalse;
		}
		if ( reinitUI && !uivm && cls.rendererStarted && !com_errorEntered ) {
			CL_InitUI();
		}
	}
}


/*
===================
CL_ForwardCommandToServer

adds the current command line as a clientCommand
things like godmode, noclip, etc, are commands directed to the server,
so when they are typed in at the console, they will need to be forwarded.
===================
*/
void CL_ForwardCommandToServer( const char *string ) {
	char	*cmd;

	cmd = Cmd_Argv(0);

	// ignore key up commands
	if ( cmd[0] == '-' ) {
		return;
	}

	if ( clc.demoplaying || clc.state < CA_CONNECTED || cmd[0] == '+' ) {
		Com_Printf ("Unknown command \"%s" S_COLOR_WHITE "\"\n", cmd);
		return;
	}
	if ( Cmd_Argc() > 1 ) {
		CL_AddReliableCommand(string, qfalse);
	} else {
		CL_AddReliableCommand(cmd, qfalse);
	}
}

/*
===================
CL_RequestMotd

===================
*/
void CL_RequestMotd( void ) {
#ifdef UPDATE_SERVER_NAME
	char		info[MAX_INFO_STRING];

	if ( !cl_motd->integer ) {
		return;
	}
	Com_Printf( "Resolving %s\n", UPDATE_SERVER_NAME );
	if ( !NET_StringToAdr( UPDATE_SERVER_NAME, &cls.updateServer, NA_IP ) ) {
		Com_Printf( "Couldn't resolve address\n" );
		return;
	}
	cls.updateServer.port = BigShort( PORT_UPDATE );
	Com_Printf( "%s resolved to %i.%i.%i.%i:%i\n", UPDATE_SERVER_NAME,
		cls.updateServer.ip[0], cls.updateServer.ip[1],
		cls.updateServer.ip[2], cls.updateServer.ip[3],
		BigShort( cls.updateServer.port ) );
	
	info[0] = 0;

	Com_sprintf( cls.updateChallenge, sizeof( cls.updateChallenge ), "%i", (int)((((unsigned int)rand() << 16) ^ (unsigned int)rand()) ^ Com_Milliseconds()));

	Info_SetValueForKey( info, "challenge", cls.updateChallenge );
	Info_SetValueForKey( info, "renderer", cls.glconfig.renderer_string );
	Info_SetValueForKey( info, "version", com_version->string );

	NET_OutOfBandPrint( NS_CLIENT, cls.updateServer, "getmotd \"%s\"\n", info );
#endif
}

/*
======================================================================

CONSOLE COMMANDS

======================================================================
*/

/*
==================
CL_ForwardToServer_f
==================
*/
void CL_ForwardToServer_f( void ) {
	if ( clc.state != CA_ACTIVE || clc.demoplaying ) {
		Com_Printf ("Not connected to a server.\n");
		return;
	}
	
	// don't forward the first argument
	if ( Cmd_Argc() > 1 ) {
		CL_AddReliableCommand(Cmd_Args(), qfalse);
	}
}

/*
==================
CL_Disconnect_f
==================
*/
void CL_Disconnect_f( void ) {
	SCR_StopCinematic();
	Cvar_Set("ui_singlePlayerActive", "0");
	// the player's own disconnect, as Escape is while connecting, ends a
	// wait for a server to come back, and a join under way
	CL_ReconnectStop( );
	cl_connectGeneration++;
	if ( clc.state != CA_DISCONNECTED && clc.state != CA_CINEMATIC ) {
		Com_Error (ERR_DISCONNECT, "Disconnected from server");
	}
}


/*
================
CL_Reconnect_f

================
*/
void CL_Reconnect_f( void ) {
	netadr_t	adr;
	char		name[MAX_OSPATH], expected[IDENT_FINGERPRINT_SIZE], rejoin[sizeof( cls.rejoin )];
	static int	restrictedRejoinAt;

	if ( !cl_reconnectAddress[0] && !cls.rejoin[0] ) {
		// a connect whose address didn't resolve left none; said to the
		// player, not to game code, which could say it every frame
		if ( !Cmd_IsRestricted() ) {
			Com_Printf( "There's no server to reconnect to.\n" );
		}
		return;
	}
	Cvar_Set("ui_singlePlayerActive", "0");
	// an address a join found wants the key the join wanted: another server
	// at that address since is passed over (CL_SessionKeyAccepted), as the
	// join's would be. A restarting server's goodbye rejoins as the join
	// went instead (CL_ReconnectAsked)
	if ( cl_reconnectAddress[0] && cl_reconnectExpected[0] ) {
		// never a keyless connect in its place
		if ( !NET_StringToAdr( cl_reconnectAddress, &adr, NA_UNSPEC ) ) {
			Com_Printf( "Couldn't read %s, the address to reconnect to.\n", cl_reconnectAddress );
			return;
		}
		Q_strncpyz( name, cl_reconnectAddress, sizeof( name ) );
		Q_strncpyz( expected, cl_reconnectExpected, sizeof( expected ) );
		Q_strncpyz( rejoin, cls.rejoin, sizeof( rejoin ) );
		// as long as the join would wait, not forever: a server there that
		// proves no key is passed over, and said (challengeResponse)
		CL_ExtConnect( name, &adr, NULL, 1, 0, RECONNECT_KEYED_MSEC, expected );
		clc.keyedReconnect = qtrue;
		// still the join's: the address and key to go back to, if this finds
		// no server with the key (CL_ExtConnect forgets them until an
		// answer), and its rejoin by code, a restarting server's goodbye's
		Q_strncpyz( cl_reconnectAddress, name, sizeof( cl_reconnectAddress ) );
		Q_strncpyz( cl_reconnectExpected, expected, sizeof( cl_reconnectExpected ) );
		Q_strncpyz( cls.rejoin, rejoin, sizeof( cls.rejoin ) );
		return;
	}
	// a connection with no address to go back to, as a web client's, joins
	// again as it was joined. The engine's own rejoin, the join it saved
	// (CL_ExtSetRejoin), runs with the player's rights though game code ran
	// reconnect: it goes only where the join went, and a join elsewhere
	// game code can't run itself. Game code's once in
	// RECONNECT_RESTRICTED_MSEC at most
	if ( !cl_reconnectAddress[0] ) {
		if ( Cmd_IsRestricted() ) {
			if ( restrictedRejoinAt && cls.realtime - restrictedRejoinAt < RECONNECT_RESTRICTED_MSEC ) {
				return;
			}
			restrictedRejoinAt = cls.realtime ? cls.realtime : 1;
		}
		Cbuf_ExecuteText( EXEC_APPEND, va( "%s\n", cls.rejoin ) );
		return;
	}
	// the address quoted, so nothing in it ends the command, with this
	// reconnect's own rights: the player's own in the player's buffer
	if ( cl_reconnectRestricted ) {
		Com_DPrintf( "reconnect: to %s, which game code or game content connected to\n", cl_reconnectAddress );
	}
	Cbuf_AddTextRestricted( va( "connect \"%s\"\n", cl_reconnectAddress ), Cmd_IsRestricted() );
}

// a server's goodbye that asks its players to reconnect, as one that's
// restarting ends it, and how long the client waits for it to come back
#define RECONNECT_ASKED		" Type /reconnect in a few seconds."
#define RECONNECT_MSEC		60000
#define RECONNECT_ASK_MSEC	2000	// between getinfos to its address
#define RECONNECT_JOIN_MSEC	5000	// between joins again
#define RECONNECT_CHAR		12		// the wait's line's characters, in 640x480's units
#define RECONNECT_LOST_MSEC	1000	// before the first join again after a connection was lost,
#define RECONNECT_LOST_SPREAD	8000	// and up to this much more, so a gateway's players don't all come at once
#define RECONNECT_JOIN_SPREAD	2500	// each join again RECONNECT_JOIN_MSEC this much early or late, for the same
// rejoins a lost connection began within RECONNECT_LOSSES_MSEC, past which
// the next loss gives up: a server that drops its players as lost after
// every join can't keep them joining. Only a connection lost within
// RECONNECT_SHORT_MSEC of its connect counts: an admin's restart of the
// gateway, which the server tells its players as a lost connection before
// the gateway's word comes, ends connections that played a while
#define RECONNECT_LOSSES		3
#define RECONNECT_LOSSES_MSEC	120000
#define RECONNECT_SHORT_MSEC	20000
// cls.realtime of the last rejoins a short connection's loss began
// (CL_ReconnectLost), 0 for none: the player's own connect clears them, as
// one to another server would
static int	cl_losses[RECONNECT_LOSSES];
// a frame this long after the last means the client couldn't run, as in a
// hidden tab or while the computer slept: the time doesn't count
#define RECONNECT_GAP_MSEC	2000

// a reconnect's wait, ended by the player
void CL_ReconnectStop( void ) {
	if ( !cls.reconnect.active ) {
		return;
	}
	cls.reconnect.active = qfalse;
	// a join it started ends too (CL_ExtConnectGeneration)
	cl_connectGeneration++;
	Com_Printf( "Not reconnecting to the server.\n" );
	// the player ended it: at the menu now, or as the connect it began ends
	CL_Leaving( EXT_LEFT_CANCELED );
	if ( clc.state == CA_DISCONNECTED ) {
		CL_Left( EXT_LEFT_CANCELED, cls.reconnect.stopped );
	}
	// a message still saying it's reconnecting gets the server's own words
	// back, the menu that shows it opened again to read them
	if ( !strcmp( Cvar_VariableString( "com_errorMessage" ), cls.reconnect.message ) ) {
		Cvar_Set( "com_errorMessage", cls.reconnect.stopped );
		if ( uivm && clc.state == CA_DISCONNECTED && ( Key_GetCatcher( ) & KEYCATCH_UI ) ) {
			VM_Call( uivm, UI_SET_ACTIVE_MENU, UIMENU_MAIN );
		}
	}
}

/*
=================
CL_ReconnectKey

A key or a click on the menu while a reconnect waits ends the wait, as
the keys that close its message: the classic menus' Enter, Escape and
click, and Team Arena's Escape and its button. A join under way, which
leaves the client at the menu, ends too. qtrue when it ended it: the key
is taken, as the menu reopened under it (CL_ReconnectStop) would take it
a step further, Team Arena's Escape from the message to its main menu's
quit
=================
*/
qboolean CL_ReconnectKey( int key ) {
	if ( !cls.reconnect.active || clc.state != CA_DISCONNECTED ||
		( Key_GetCatcher( ) & ( KEYCATCH_UI | KEYCATCH_CONSOLE ) ) != KEYCATCH_UI ) {
		return qfalse;
	}
	switch ( key ) {
	case K_ENTER:
	case K_KP_ENTER:
	case K_ESCAPE:
	case K_MOUSE1:
		CL_ReconnectStop( );
		return qtrue;
	default:
		return qfalse;
	}
}

// a delay msec, spread msec early or late at random (each client its
// own: rand's seed is the second the program started)
static int CL_ReconnectSpread( int msec, int spread ) {
	unsigned	r;

	Com_RandomBytes( (byte *)&r, sizeof( r ) );
	return msec - spread + (int)( r % (unsigned)( 2 * spread + 1 ) );
}

// a wait begun, its way back command, asking server's address first, or
// joining again with no address (NULL), and its first try delay msec on:
// its words are the caller's
static void CL_ReconnectBegin( const char *command, const netadr_t *server, int delay ) {
	Com_Memset( &cls.reconnect, 0, sizeof( cls.reconnect ) );
	Q_strncpyz( cls.reconnect.command, command, sizeof( cls.reconnect.command ) );
	cls.reconnect.server.type = NA_BAD;
	if ( server ) {
		cls.reconnect.server = *server;
	}
	cls.reconnect.active = qtrue;
	cls.reconnect.startTime = cls.reconnect.lastTime = cls.realtime;
	cls.reconnect.nextTime = cls.realtime + delay;
}

/*
=================
CL_ReconnectAsked

A server's disconnect, run by cgame in the game or as it enters it: when its
machine kind is "restart" (SV_FinalMessage on EXIT_RESTART), the client
reconnects by itself, unless cl_autoReconnect is off, a demo plays, one is
under way already, or nothing goes back (a listen server's). Its way back:
an extension's command, as a join by code goes (CL_ExtSetRejoin), or
reconnect, once the server's address answers a getinfo. The menu shows the
goodbye meanwhile (CL_ReconnectFrame). Any trailing RECONNECT_ASKED hint
in the human display text is trimmed for display only, never as the trigger.
=================
*/
void CL_ReconnectAsked( const char *reason, const char *kind ) {
	size_t		length = strlen( reason ), asked = strlen( RECONNECT_ASKED );
	qboolean	hasHint = length >= asked && !strcmp( reason + length - asked, RECONNECT_ASKED );
	const char	*sep;

	if ( !cl_autoReconnect->integer || clc.demoplaying || clc.state < CA_PRIMED || cls.reconnect.active ||
		strcmp( kind, DISCONNECT_KIND_RESTART ) ) {
		return;
	}
	// the server is only now going down: a first try that comes before it's
	// back finds nothing and the next tries again
	if ( cls.rejoin[0] ) {
		// every player of a restarting server's gateway joins again, so not
		// all at once
		CL_ReconnectBegin( cls.rejoin, NULL, CL_ReconnectSpread( RECONNECT_JOIN_MSEC, RECONNECT_JOIN_SPREAD ) );
	} else if ( cl_reconnectAddress[0] && ( clc.serverAddress.type == NA_IP || clc.serverAddress.type == NA_IP6 ) ) {
		CL_ReconnectBegin( "reconnect", &clc.serverAddress, RECONNECT_ASK_MSEC );
	} else {
		return;
	}
	Q_strncpyz( cls.reconnect.reason, reason,
		MIN( sizeof( cls.reconnect.reason ), ( hasHint ? length - asked : length ) + 1 ) );
	sep = cls.reconnect.reason[0] ? " " : "";
	Com_sprintf( cls.reconnect.message, sizeof( cls.reconnect.message ),
		"Server disconnected - %s%sReconnecting when it's back.", cls.reconnect.reason, sep );
	Com_sprintf( cls.reconnect.stopped, sizeof( cls.reconnect.stopped ), "Server disconnected - %s", reason );
	Com_sprintf( cls.reconnect.gaveUp, sizeof( cls.reconnect.gaveUp ),
		"Server disconnected - %s%sIt didn't come back within a minute. Type /reconnect to try again.",
		cls.reconnect.reason, sep );
}

/*
=================
CL_ReconnectLost

A connection its transport lost, in the game or as it entered it, rather
than one the player or the server ended: the client joins again by itself,
as it was joined (CL_ExtSetRejoin), unless cl_autoReconnect is off, a demo
plays, a wait is under way already, nothing goes back, or another
connection took its place. The menu says why meanwhile: the player was
away, or the connection was lost; the drop that follows shows it
(CL_ReconnectFrame). Its first try comes 1 to 9 s on, at random, so a
gateway's players don't all come back at once. A fourth loss within two
minutes of the first of the last three rejoins gives up, counting only
connections lost within RECONNECT_SHORT_MSEC of their connect. Returns
the drop's words: failure, or why it gave up
=================
*/
static const char *CL_ReconnectLost( const char *failure, netLoss_t loss ) {
	static char	gaveUp[MAX_STRING_CHARS];
	int			*losses = cl_losses;
	const char	*why = loss == NET_LOST_AWAY ? "You were away." : "Connection lost.";
	int			i, oldest = 0;

	if ( !cl_autoReconnect->integer || clc.demoplaying || clc.state < CA_PRIMED || cls.reconnect.active ||
		!cls.rejoin[0] || loss == NET_LOST_FINAL ) {
		// a connection the server never answered, not even its challenge,
		// wasn't lost: it never reached the server
		CL_Leaving( loss == NET_LOST_FINAL ? EXT_LEFT_REPLACED : clc.state < CA_CHALLENGING ? EXT_LEFT_UNREACHED :
			EXT_LEFT_LOST );
		return failure;
	}
	if ( cls.realtime - cl_connectedAt < RECONNECT_SHORT_MSEC ) {
		for ( i = 1; i < RECONNECT_LOSSES; i++ ) {
			if ( losses[i] - losses[oldest] < 0 ) {
				oldest = i;
			}
		}
		if ( losses[oldest] && cls.realtime - losses[oldest] < RECONNECT_LOSSES_MSEC ) {
			Com_sprintf( gaveUp, sizeof( gaveUp ), "%s It lost the connection %d times in two minutes, so it stopped "
				"rejoining. Type /reconnect to try again.", failure, RECONNECT_LOSSES + 1 );
			CL_Leaving( loss == NET_LOST_AWAY ? EXT_LEFT_GAVE_UP_AWAY : EXT_LEFT_GAVE_UP_LOST );
			return gaveUp;
		}
		losses[oldest] = cls.realtime ? cls.realtime : 1;
	}
	// every player of a gateway that stopped comes back, so not all at once
	CL_ReconnectBegin( cls.rejoin, NULL, RECONNECT_LOST_MSEC + CL_ReconnectSpread( RECONNECT_LOST_SPREAD / 2,
		RECONNECT_LOST_SPREAD / 2 ) );
	cls.reconnect.lost = qtrue;
	cls.reconnect.away = loss == NET_LOST_AWAY;
	Q_strncpyz( cls.reconnect.reason, failure, sizeof( cls.reconnect.reason ) );
	Com_sprintf( cls.reconnect.message, sizeof( cls.reconnect.message ), "%s Rejoining...", why );
	Com_sprintf( cls.reconnect.stopped, sizeof( cls.reconnect.stopped ), "%s Type /reconnect to rejoin.", failure );
	Com_sprintf( cls.reconnect.gaveUp, sizeof( cls.reconnect.gaveUp ), "%s It couldn't rejoin within a minute. Type "
		"/reconnect to try again.", why );
	Com_Printf( "%s %s Rejoining by itself.\n", why, failure );
	return failure;
}

/*
=================
CL_ReconnectDropped

A server's disconnect, as for CL_ReconnectAsked: on a web connection, the
server drops a player its gateway let go (rtc_left idle or shutdown) with a
machine kind ("away" or "lost", SV_DropClientAs). That's a lost connection,
joined again by itself as CL_ReconnectLost joins one, worded as the
transport says when it already knows, else by the server's kind. Any other
kind, as a kick's, is the server's own end of the game, even when the
connection is gone already. Returns the drop's words when it gave up
rejoining (CL_ReconnectLost), else NULL for the server's own.
=================
*/
const char *CL_ReconnectDropped( const char *kind ) {
	netLoss_t	loss, known;
	const char	*failure, *transport, *said;

	if ( clc.serverAddress.type != NA_WEB ) {
		return NULL;
	}
	if ( !strcmp( kind, DISCONNECT_KIND_AWAY ) ) {
		failure = "The server let the connection go while the game was hidden.";
		loss = NET_LOST_AWAY;
	} else if ( !strcmp( kind, DISCONNECT_KIND_LOST ) ) {
		failure = "The server lost the connection.";
		loss = NET_LOST;
	} else {
		return NULL;
	}
	transport = NET_ConnectionFailure( clc.serverAddress, &known );
	if ( transport ) {
		failure = transport;
		loss = known;
	}
	said = CL_ReconnectLost( failure, loss );
	return said != failure ? said : NULL;
}

// the way back, from the console as the player's command would run
static void CL_ReconnectTry( void ) {
	cls.reconnect.trying = qtrue;
	cls.reconnect.left = qfalse;
	// a join that found nothing leaves the client at the menu, which
	// waits this long for one that did
	cls.reconnect.nextTime = cls.realtime + CL_ReconnectSpread( RECONNECT_JOIN_MSEC, RECONNECT_JOIN_SPREAD );
	cls.reconnect.own = qtrue;
	Com_Printf( "The server is back; reconnecting.\n" );
	Cbuf_AddText( va( "%s\n", cls.reconnect.command ) );
}

/*
=================
CL_ReconnectFrame

The reconnect under way, each frame before the menu comes up: the menu's
message says the client is waiting, closing it stops the wait, the server
is asked again, and the wait ends after RECONNECT_MSEC, saying so. A way
back that ended without the server answering, a join that found nothing
or a connect that gave up, gives the menu its message back
=================
*/
static void CL_ReconnectFrame( void ) {
	qboolean	hidden;
	int			gap;

	if ( !cls.reconnect.active ) {
		return;
	}
	// a game begun meanwhile without a challenge, as a local server's (map)
	if ( clc.state >= CA_CONNECTED && clc.state <= CA_ACTIVE ) {
		cls.reconnect.active = qfalse;
		return;
	}
	// the minute is the client's own: time it couldn't run, or that nobody
	// could see it, doesn't count, and it tries again once it's seen
	hidden = Sys_Hidden( );
	gap = cls.realtime - cls.reconnect.lastTime;
	cls.reconnect.lastTime = cls.realtime;
	if ( hidden || gap > RECONNECT_GAP_MSEC ) {
		cls.reconnect.startTime += gap;
		cls.reconnect.nextTime = MAX( cls.reconnect.nextTime + gap, cls.realtime );
	}
	if ( hidden ) {
		return;
	}
	if ( cls.realtime - cls.reconnect.startTime >= RECONNECT_MSEC ) {
		cls.reconnect.active = qfalse;
		CL_Leaving( !cls.reconnect.lost ? EXT_LEFT_GAVE_UP_BACK : cls.reconnect.away ? EXT_LEFT_GAVE_UP_AWAY :
			EXT_LEFT_GAVE_UP_LOST );
		Com_Error( ERR_DROP, "%s", cls.reconnect.gaveUp );
	}
	if ( clc.state != CA_DISCONNECTED ) {
		cls.reconnect.left |= cls.reconnect.trying;
		return;
	}
	if ( cls.reconnect.trying ) {
		if ( cls.reconnect.left ) {
			// a connect that gave up: its error replaced the message
			cls.reconnect.trying = qfalse;
			cls.reconnect.shown = qfalse;
		} else if ( cls.realtime - cls.reconnect.nextTime >= 0 ) {
			// a join that found nothing, the message still the menu's
			cls.reconnect.trying = qfalse;
		}
	}
	if ( !cls.reconnect.shown ) {
		cls.reconnect.shown = qtrue;
		Cvar_Set( "com_errorMessage", cls.reconnect.message );
	} else if ( strcmp( Cvar_VariableString( "com_errorMessage" ), cls.reconnect.message ) ) {
		// the player closed it
		CL_ReconnectStop( );
		return;
	}
	if ( cls.realtime - cls.reconnect.nextTime < 0 ) {
		return;
	}
	if ( cls.reconnect.server.type == NA_BAD ) {
		CL_ReconnectTry();
	} else {
		cls.reconnect.nextTime = cls.realtime + RECONNECT_ASK_MSEC;
		NET_OutOfBandPrint( NS_CLIENT, cls.reconnect.server, "getinfo reconnect" );
	}
}

/*
=================
CL_ReconnectDraw

The wait's line, under whatever menu or connect screen shows
=================
*/
void CL_ReconnectDraw( void ) {
	const char	*s;
	int			left;

	if ( !cls.reconnect.active ) {
		return;
	}
	left = ( RECONNECT_MSEC - ( cls.realtime - cls.reconnect.startTime ) + 999 ) / 1000;
	s = va( "%s %d", cls.reconnect.lost ? "Rejoining..." : "Reconnecting...", MAX( left, 0 ) );
	// between the classic menus' message and their prompt, in characters
	// small enough to sit inside Team Arena's narrower message panel too;
	// in the menus' centered 640x480, which a tall window, a phone's in
	// portrait, doesn't stretch
	SCR_SetPlacement( PLACE_CENTER, PLACE_CENTER );
	SCR_DrawStringExt( ( SCREEN_WIDTH - RECONNECT_CHAR * (int)strlen( s ) ) / 2, SCREEN_HEIGHT - 150, RECONNECT_CHAR, s,
		colorWhite, qtrue, qtrue );
	SCR_SetPlacement( PLACE_STRETCH, PLACE_STRETCH );
}

int CL_ExtConnectGeneration( void ) {
	return cl_connectGeneration;
}

qboolean CL_ExtCancel( void ) {
	qboolean	waiting;

	if ( clc.demoplaying || clc.state == CA_ACTIVE || clc.state == CA_CINEMATIC ) {
		return qfalse;
	}
	waiting = cls.reconnect.active;
	// a wait to rejoin: at the menu, told as canceled there; or the connect
	// its try began, which ends below with the wait's words
	if ( waiting ) {
		CL_ReconnectStop();
		if ( clc.state <= CA_DISCONNECTED ) {
			return qtrue;
		}
	}
	// a connect that reached the match, changing maps now: a match, not
	// a connect to cancel
	if ( clc.state <= CA_DISCONNECTED || cls.connectInMatch ) {
		return qfalse;
	}
	CL_Leaving( EXT_LEFT_CANCELED );
	// a connect of its own, which no wait's words describe
	if ( !waiting ) {
		cls.reconnect.stopped[0] = '\0';
	}
	cl_connectGeneration++;
	Com_Error( ERR_DISCONNECT, "Disconnected from server" );
	return qtrue;
}

void CL_ExtLeft( extLeft_t kind, const char *reason ) {
	if ( kind >= 0 && kind < EXT_LEFT_KINDS ) {
		CL_Left( kind, reason ? reason : "" );
	}
}

void CL_ExtSetRejoin( const char *command ) {
	Q_strncpyz( cls.rejoin, command ? command : "", sizeof( cls.rejoin ) );
}

/*
=================
CL_SessionForget

What a connect's session holds, wiped: a new connect, a new challenge or
a disconnect starts again with nothing
=================
*/
static void CL_SessionForget( void ) {
	Noise_Wipe( &clc.session );
	Noise_Wipe( &cl_sessionCopy );
	Ident_Wipe( clc.sessionFirst, sizeof( clc.sessionFirst ) );
	Ident_Wipe( clc.sessionFinish, sizeof( clc.sessionFinish ) );
	Ident_Wipe( clc.sendKey, sizeof( clc.sendKey ) );
	Ident_Wipe( clc.receiveKey, sizeof( clc.receiveKey ) );
	OFD_SessionWipe( &clc.ofd );
	clc.sessionFinishLength = clc.sessionFinishSends = 0;
	clc.sessionPending = clc.sessionProven = qfalse;
}

/*
=================
CL_SessionUp

The session's first sealed datagram opened: a key the connect expected is
the one its address is remembered by from now on, in place of any before,
and one seen for the first time is remembered (the handshake design, 14.5)
=================
*/
static void CL_SessionUp( void ) {
	char	fingerprint[IDENT_FINGERPRINT_SIZE];

	if ( clc.keyTrust == KEY_UNTRUSTED || ( !clc.keyAddress[0] && !clc.keyName[0] ) ) {
		return;
	}
	Ident_Fingerprint( clc.serverKey, fingerprint );
	if ( !CL_RememberKey( clc.keyName, clc.keyAddress, clc.serverKey ) ) {
		Com_Printf( S_COLOR_YELLOW "WARNING: couldn't remember the server at %s by its key %s.\n",
			clc.keyName[0] ? clc.keyName : clc.keyAddress, fingerprint );
	} else if ( clc.keyTrust == KEY_FIRST_USE ) {
		Com_Printf( "The first join of %s: it's remembered by its key %s, which it must prove from now on.\n",
			clc.keyName[0] ? clc.keyName : clc.keyAddress, fingerprint );
	}
}

/*
=================
CL_AcceptKey_f

acceptkey: trusts the key a connect stopped for, a server's new key for
an address remembered by another, or a private address's joined without
its secrets, and joins again; or, for an address
that answered without the session though remembered by a key, forgets the
key and connects plainly. Refused to game code and game content, as join
is, so a mod's menu can't run it after a refused join
=================
*/
static void CL_AcceptKey_f( void ) {
	char		address[NET_ADDRSTRMAXLEN], name[MAX_OSPATH], fingerprint[IDENT_FINGERPRINT_SIZE];
	qboolean	pinned = qfalse;

	if ( Cmd_IsRestricted() ) {
		Com_Printf( "acceptkey can't be run by game code or game content.\n" );
		return;
	}
	if ( !cls.acceptAddress[0] ) {
		Com_Printf( "No connect stopped for a server's key, so there's no key to accept.\n" );
		return;
	}
	Q_strncpyz( address, cls.acceptAddress, sizeof( address ) );
	Q_strncpyz( name, cls.acceptName, sizeof( name ) );
	cls.acceptAddress[0] = '\0';
	cls.acceptPrompt = qfalse;
	cls.acceptCursorValid = qfalse;
	if ( cls.acceptKeyless ) {
		if ( name[0] ) {
			Com_ForgetServerKey( name );
		}
		Com_ForgetServerKey( address );
		LAN_UpdateRecentKey( address, NULL );
		Com_Printf( "%s is no longer remembered by a key.\n", name[0] ? name : address );
	} else {
		Ident_Fingerprint( cls.acceptKey, fingerprint );
		if ( !CL_RememberKey( name, address, cls.acceptKey ) ) {
			Com_Printf( "Couldn't remember %s by the key %s.\n", name[0] ? name : address, fingerprint );
			return;
		}
		pinned = LAN_UpdateRecentKey( address, fingerprint );
		Com_Printf( "%s is remembered by the key %s now.\n", name[0] ? name : address, fingerprint );
	}
	// by the name it was dialed by, which reads as the address did; keep the
	// updated pin when the server was pinned in cl_recentServers
	if ( pinned ) {
		Cbuf_AddText( va( "connect \"%s@%s\"\n", name[0] ? name : address, fingerprint ) );
	} else {
		Cbuf_AddText( va( "connect \"%s\"\n", name[0] ? name : address ) );
	}
}

static qboolean CL_AcceptKeyActive( void ) {
	if ( !cls.acceptPrompt || !cls.acceptAddress[0] || clc.state != CA_DISCONNECTED ||
		( Key_GetCatcher( ) & ( KEYCATCH_UI | KEYCATCH_CONSOLE ) ) != KEYCATCH_UI ) {
		return qfalse;
	}
	if ( !Cvar_VariableString( "com_errorMessage" )[0] ) {
		cls.acceptPrompt = qfalse;
		return qfalse;
	}
	return qtrue;
}

#define ACCEPTKEY_GUARD_MSEC	500		// ignore reflex key/click taps right after the prompt appears

static const char *CL_AcceptKeyButton( float rect[4] ) {
	const char	*label = cls.acceptKeyless ? "[Y] FORGET KEY & CONNECT" : "[Y] TRUST NEW KEY & RECONNECT";
	float		bw = (float)strlen( label ) * 10.0f + 28.0f;
	float		bh = 26.0f;

	rect[0] = ( SCREEN_WIDTH - bw ) * 0.5f;
	rect[1] = 334.0f;
	rect[2] = bw;
	rect[3] = bh;
	return label;
}

static qboolean CL_AcceptKeyHit( float cx, float cy ) {
	float	rect[4];

	CL_AcceptKeyButton( rect );
	return cx >= rect[0] && cx <= rect[0] + rect[2] && cy >= rect[1] && cy <= rect[1] + rect[3];
}

void CL_AcceptKeyPointer( float x, float y ) {
	int		area[4];
	float	scale, xbias, ybias;

	if ( !CL_AcceptKeyActive() ) {
		return;
	}
	CL_GetSafeArea( area );
	scale = MIN( area[2] / (float)SCREEN_WIDTH, area[3] / (float)SCREEN_HEIGHT );
	if ( scale <= 0.0f ) {
		return;
	}
	xbias = area[0] + 0.5f * ( area[2] - SCREEN_WIDTH * scale );
	ybias = area[1] + 0.5f * ( area[3] - SCREEN_HEIGHT * scale );
	cls.acceptCursorX = ( x - xbias ) / scale;
	cls.acceptCursorY = ( y - ybias ) / scale;
	cls.acceptCursorValid = qtrue;
}

void CL_AcceptKeyDraw( void ) {
	float		rect[4];
	const char	*label;
	qboolean	hovered;
	vec4_t		bg = { 0.14f, 0.04f, 0.04f, 0.92f };
	vec4_t		bgHover = { 0.34f, 0.09f, 0.08f, 0.96f };
	vec4_t		border = { 0.85f, 0.30f, 0.22f, 0.95f };
	vec4_t		borderHover = { 1.0f, 0.72f, 0.36f, 1.0f };

	if ( !CL_AcceptKeyActive() ) {
		return;
	}
	label = CL_AcceptKeyButton( rect );
	hovered = cls.acceptCursorValid && CL_AcceptKeyHit( cls.acceptCursorX, cls.acceptCursorY );
	SCR_SetPlacement( PLACE_CENTER, PLACE_CENTER );
	SCR_FillRect( rect[0] - 1.0f, rect[1] - 1.0f, rect[2] + 2.0f, rect[3] + 2.0f, hovered ? borderHover : border );
	SCR_FillRect( rect[0], rect[1], rect[2], rect[3], hovered ? bgHover : bg );
	SCR_DrawStringExt( (int)( rect[0] + 14.0f ), (int)( rect[1] + 8.0f ), 10.0f, label,
		hovered ? colorYellow : colorWhite, qtrue, qtrue );
	SCR_SetPlacement( PLACE_STRETCH, PLACE_STRETCH );
}

qboolean CL_AcceptKeyKey( int key ) {
	qboolean	ready;

	if ( !CL_AcceptKeyActive() ) {
		return qfalse;
	}
	ready = cls.realtime - cls.acceptPromptAt >= ACCEPTKEY_GUARD_MSEC;
	if ( !ready ) {
		if ( key == 'y' || key == K_PAD0_Y || key == K_ENTER || key == K_KP_ENTER ||
			key == K_ESCAPE || key == K_MOUSE1 ) {
			return qtrue;
		}
		return qfalse;
	}
	if ( key == 'y' || key == K_PAD0_Y ||
		( key == K_MOUSE1 && cls.acceptCursorValid && CL_AcceptKeyHit( cls.acceptCursorX, cls.acceptCursorY ) ) ) {
		cls.acceptPrompt = qfalse;
		cls.acceptCursorValid = qfalse;
		Cvar_Set( "com_errorMessage", "" );
		CL_AcceptKey_f();
		return qtrue;
	}
	if ( key == K_ENTER || key == K_KP_ENTER || key == K_ESCAPE || key == K_MOUSE1 ) {
		cls.acceptPrompt = qfalse;
		cls.acceptCursorValid = qfalse;
	}
	return qfalse;
}

// the next word of a command as the server's tokenizer reads it
// (Cmd_TokenizeString): past spaces and comments, quoted, or ended by a
// space, a quote or a comment's start, so no spelling of a word can pass
// for another
static const char *CL_CommandWord( const char **text, char *word, int size ) {
	const char	*s = *text;
	int			length = 0;

	// spaces and comments, as Cmd_TokenizeString skips them: // ends the
	// line, and /* */ is passed over, its */ found from the / that opens it
	for ( ;; ) {
		while ( *s && *s <= ' ' ) {
			s++;
		}
		if ( s[0] == '/' && s[1] == '/' ) {
			s += strlen( s );
		} else if ( s[0] == '/' && s[1] == '*' ) {
			while ( *s && ( s[0] != '*' || s[1] != '/' ) ) {
				s++;
			}
			s += *s ? 2 : 0;
			continue;
		}
		break;
	}
	if ( *s == '"' ) {
		for ( s++; *s && *s != '"'; s++ ) {
			if ( length < size - 1 ) {
				word[length++] = *s;
			}
		}
		if ( *s ) {
			s++;
		}
	} else {
		for ( ; *s > ' ' && *s != '"' && !( s[0] == '/' && ( s[1] == '/' || s[1] == '*' ) ); s++ ) {
			if ( length < size - 1 ) {
				word[length++] = *s;
			}
		}
	}
	word[length] = '\0';
	*text = s;
	return word;
}

/*
=================
CL_SecretWithheld

Whether a command for the server is a secret this connection mustn't
carry (the handshake design, 14.5's client refusals), saying why. Every
secret goes only over a sealed session, or to this process's own server:
none to a private address's new key the player hasn't trusted;
login_set only to a key the connect expected or remembered from before;
login to any, the key said as it goes; claim, given as the server printed
it, CODE@fingerprint, only to the key of that fingerprint, then
remembered, and sent as "claim CODE" in rewritten, which is "" otherwise
=================
*/
static qboolean CL_SecretWithheld( const char *text, char *rewritten, int size ) {
	char		command[16], word[MAX_TOKEN_CHARS], rest[2], fingerprint[IDENT_FINGERPRINT_SIZE];
	const char	*at;
	qboolean	sealed = clc.netchan.sealed && !clc.netchan.failed;

	rewritten[0] = '\0';
	CL_CommandWord( &text, command, sizeof( command ) );
	if ( clc.netchan.remoteAddress.type == NA_LOOPBACK ||
		( Q_stricmp( command, "login" ) && Q_stricmp( command, "login_set" ) && Q_stricmp( command, "claim" ) ) ) {
		return qfalse;
	}
	if ( !sealed ) {
		Com_Printf( "%s goes only over a session with the server's key, and this connection has none, so it "
			"wasn't sent.\n", command );
		return qtrue;
	}
	Ident_Fingerprint( clc.serverKey, fingerprint );
	// a private address's new key, which the player hasn't trusted
	if ( clc.keyTrust == KEY_UNTRUSTED ) {
		Com_Printf( "%s wasn't sent: this server's key, %s, isn't the one %s is remembered by. /acceptkey trusts "
			"the new one.\n", command, fingerprint, clc.keyAddress );
		return qtrue;
	}
	if ( !Q_stricmp( command, "login_set" ) ) {
		if ( clc.keyTrust != KEY_EXPECTED && clc.keyTrust != KEY_REMEMBERED ) {
			Com_Printf( "login_set goes only to a server whose key a join code gave or an earlier join saw, and "
				"this is the first join of this one, key %s, so it wasn't sent. It goes from the next join on.\n",
				fingerprint );
			return qtrue;
		}
		return qfalse;
	}
	if ( !Q_stricmp( command, "login" ) ) {
		Com_Printf( "Your login goes to the server whose key is %s.\n", fingerprint );
		return qfalse;
	}
	CL_CommandWord( &text, word, sizeof( word ) );
	at = strchr( word, '@' );
	if ( !at || CL_CommandWord( &text, rest, sizeof( rest ) )[0] ) {
		Com_Printf( "usage: claim <code>@<fingerprint>, as the server printed it\n" );
		return qtrue;
	}
	if ( Q_stricmp( at + 1, fingerprint ) ) {
		Com_Printf( "This server's key is %s, not %s, so the claim wasn't sent.\n", fingerprint, at + 1 );
		return qtrue;
	}
	Com_sprintf( rewritten, size, "claim %.*s", (int)( at - word ), word );
	// the claimed key is the server's, as its owner's code says
	if ( ( clc.keyAddress[0] || clc.keyName[0] ) && CL_RememberKey( clc.keyName, clc.keyAddress, clc.serverKey ) ) {
		clc.keyTrust = KEY_REMEMBERED;
	}
	return qfalse;
}

/*
=================
CL_NewChallenge

A client challenge, which the server's challengeResponse echoes so no one
else's answer is taken: from the system's randomness, or without it the
classic guessable number, as a stock server needs one either way
=================
*/
static int CL_NewChallenge( void ) {
	int		challenge;

	if ( !Com_RandomSecret( (byte *)&challenge, sizeof( challenge ) ) ) {
		challenge = (int)( ( ( (unsigned int)rand() << 16 ) ^ (unsigned int)rand() ) ^ Com_Milliseconds() );
	}
	return challenge;
}

/*
==================
CL_ConnectBegin, CL_ConnectSend

A connect's start, shared by connect and CL_ExtConnect: whatever is
running stopped, then, once clc.serverAddress is set, the state the
challenge requests go out from
==================
*/
static void CL_ConnectBegin( const char *server ) {
	Cvar_Set("ui_singlePlayerActive", "0");

	cl_connectGeneration++;
	cls.connectInMatch = qfalse;
	Hooks_ClientConnecting();
	// a connect the player began ends the wait for a server to come back:
	// any but the first after the wait's own try, which is that try's
	if ( !cls.reconnect.trying || !cls.reconnect.own ) {
		cls.reconnect.active = qfalse;
		// and starts the count of losses again, to this server or another
		Com_Memset( cl_losses, 0, sizeof( cl_losses ) );
	}
	cls.reconnect.own = qfalse;
	cl_connectedAt = cls.realtime;
	cls.rejoin[0] = '\0';
	// none dialed yet: set as the address resolves, or a candidate answers
	Com_Memset( &clc.dialed, 0, sizeof( clc.dialed ) );
	// and a key a stopped connect offered is the player's to accept
	// before another connect, never after
	cls.acceptAddress[0] = '\0';
	cls.acceptName[0] = clc.keyName[0] = '\0';
	clc.expectedRestricted = qfalse;
	cls.acceptPrompt = qfalse;
	cls.acceptCursorValid = qfalse;

	// fire a message off to the motd server
	CL_RequestMotd();

	// clear any previous "server full" type messages
	clc.serverMessage[0] = 0;

	if ( com_sv_running->integer && !strcmp( server, "localhost" ) ) {
		// if running a local server, kill it
		SV_Shutdown( "Server quit" );
	}

	// make sure a local server is killed
	Cvar_Set( "sv_killserver", "1" );
	SV_Frame( 0 );

	noGameRestart = qtrue;
	CL_Disconnect( qtrue );
	Con_Close();

	Q_strncpyz( clc.servername, server, sizeof(clc.servername) );
}

// what goes by the server's address: the paks played with the player's
// own versions, and the GUID
static void CL_ConnectTarget( void ) {
	// a web connection's address is an id that starts again in each page,
	// so a join, which expects the server's key, goes by its fingerprint
	const char	*serverString = clc.serverAddress.type == NA_WEB && clc.expectedFingerprint[0] ?
		clc.expectedFingerprint : NET_AdrToStringwPort( clc.serverAddress );

	// the paks played with the player's own versions are that server's
	if ( !NET_CompareAdr( clc.serverAddress, cls.ownVersionsServer ) ) {
		FS_ForgetOwnVersions();
		cls.ownVersionsNote[0] = '\0';
	}

	if( cl_guidServerUniq->integer )
		CL_UpdateGUID( serverString, strlen( serverString ) );
	else
		CL_UpdateGUID( NULL, 0 );
}

static void CL_ConnectSend( void ) {
	// a candidate connect's waits for the server that answers
	if ( !clc.numCandidates ) {
		CL_ConnectTarget();
	}

	// if we aren't playing on a lan, we need to authenticate
	// with the cd key. A candidate connect always asks for the challenge,
	// whose answer is the server's
	if(!clc.numCandidates && NET_IsLocalAddress(clc.serverAddress))
		clc.state = CA_CHALLENGING;
	else
	{
		clc.state = CA_CONNECTING;
		
		// Set a client challenge number that ideally is mirrored back by the server.
		clc.challenge = CL_NewChallenge();
	}
	// a new connect, with a handshake of its own
	CL_SessionForget();
	clc.challengeTag[0] = '\0';

	Key_SetCatcher( 0 );
	clc.connectTime = -99999;	// CL_CheckForResend() will fire immediately
	clc.connectPacketCount = 0;

	// server connection string
	Cvar_Set( "cl_currentServerAddress", clc.servername );
}

/*
================
CL_DialedName

A connect's server as a name and port, lowercase, for the key it's
remembered by (CL_RememberedKey); "" for one dialed by address, IPv4 or
IPv6, or loopback's, whose address is the key's alone, and for a host of
anything but letters, digits, '-' and '.', which a resolver may still
have read an address from ("1.2.3.4\n5.6.7.8"): its line in
known_servers.txt would be another's
================
*/
static void CL_DialedName( const char *server, netadr_t adr, char *name, int size ) {
	char		host[MAX_OSPATH];
	const char	*colon = strchr( server, ':' ), *c;

	name[0] = '\0';
	// an IPv6 address, bracketed or bare, has more than one colon
	if ( ( adr.type != NA_IP && adr.type != NA_IP6 ) || server[0] == '[' || ( colon && strchr( colon + 1, ':' ) ) ) {
		return;
	}
	Q_strncpyz( host, server, colon ? MIN( (int)sizeof( host ), (int)( colon - server ) + 1 ) : (int)sizeof( host ) );
	if ( !host[0] || !Q_stricmp( host, NET_AdrToString( adr ) ) || !Q_stricmp( host, "localhost" ) ) {
		return;
	}
	for ( c = host; *c; c++ ) {
		if ( !Q_isalpha( *c ) && !( *c >= '0' && *c <= '9' ) && *c != '-' && *c != '.' ) {
			return;
		}
	}
	Q_strlwr( host );
	Com_sprintf( name, size, "%s:%i", host, (unsigned short)BigShort( adr.port ) );
}

/*
================
CL_Connect_f

================
*/
void CL_Connect_f( void ) {
	char	server[MAX_OSPATH], expected[IDENT_FINGERPRINT_SIZE];
	char	*at;
	int argc = Cmd_Argc();
	netadrtype_t family = NA_UNSPEC;

	if ( argc != 2 && argc != 3 ) {
		Com_Printf( "usage: connect [-4|-6] server[@fingerprint]\n");
		return;	
	}
	
	if(argc == 2)
		Q_strncpyz( server, Cmd_Argv(1), sizeof( server ) );
	else
	{
		if(!strcmp(Cmd_Argv(1), "-4"))
			family = NA_IP;
		else if(!strcmp(Cmd_Argv(1), "-6"))
			family = NA_IP6;
		else
			Com_Printf( "warning: only -4 or -6 as address type understood.\n");
		
		Q_strncpyz( server, Cmd_Argv(2), sizeof( server ) );
	}

	expected[0] = '\0';
	at = strrchr( server, '@' );
	if ( at ) {
		if ( !Ident_ValidFingerprint( at + 1, expected ) ) {
			Com_Printf( "Bad server key fingerprint\n" );
			return;
		}
		*at = '\0';
	}

	// reconnect expects no key unless this connect names one
	cl_reconnectAddress[0] = '\0';
	cl_reconnectExpected[0] = '\0';

	CL_ConnectBegin( server );

	if (!NET_StringToAdr(clc.servername, &clc.serverAddress, family) ) {
		Com_Printf ("Bad server address\n");
		clc.state = CA_DISCONNECTED;
		return;
	}
	if (clc.serverAddress.port == 0) {
		clc.serverAddress.port = BigShort( PORT_SERVER );
	}
	// reconnect goes back here, printed as NET_StringToAdr reads it again,
	// loopback's as localhost
	Q_strncpyz( cl_reconnectAddress, NET_IsLocalAddress( clc.serverAddress ) ? "localhost" :
		NET_AdrToStringwPort( clc.serverAddress ), sizeof( cl_reconnectAddress ) );
	cl_reconnectRestricted = Cmd_IsRestricted();
	clc.dialed = clc.serverAddress;
	CL_DialedName( server, clc.serverAddress, clc.keyName, sizeof( clc.keyName ) );
	if ( expected[0] ) {
		Q_strncpyz( clc.expectedFingerprint, expected, sizeof( clc.expectedFingerprint ) );
		clc.expectedRestricted = cl_reconnectRestricted;
		if ( !cl_reconnectRestricted ) {
			Q_strncpyz( cl_reconnectExpected, expected, sizeof( cl_reconnectExpected ) );
		}
		clc.keyedReconnect = qtrue;
		clc.giveUpAt = cls.realtime + RECONNECT_KEYED_MSEC;
	}

	Com_Printf( "%s resolved to %s\n", clc.servername, NET_AdrToStringwPort(clc.serverAddress));

	CL_ConnectSend();
}

/*
================
CL_ExtConnect

A connect to whichever of several addresses answers first, as an
extension starts it: each is sent the challenge request, every
FAST_RETRANSMIT for fastMsec and then as connect sends it, until one
answers or giveUpMsec pass. With an expected key's fingerprint, an answer
from a server that doesn't prove that key is passed over, its address
dropped, and the connect ends once none is left. name is what the
connect is shown as
================
*/
void CL_ExtConnect( const char *name, const netadr_t *candidates, const int *delays, int count, int fastMsec,
	int giveUpMsec, const char *expectedFingerprint ) {
	int		i;

	if ( count < 1 ) {
		return;
	}
	count = MIN( count, MAX_CONNECT_CANDIDATES );
	// reconnect goes to the address that answers, once one does
	cl_reconnectAddress[0] = '\0';
	cl_reconnectExpected[0] = '\0';
	CL_ConnectBegin( name );
	for ( i = 0; i < count; i++ ) {
		clc.candidates[i].adr = candidates[i];
		clc.candidates[i].from = cls.realtime + ( delays ? MAX( 0, delays[i] ) : 0 );
	}
	clc.numCandidates = count;
	clc.serverAddress = candidates[0];
	clc.fastUntil = fastMsec > 0 ? cls.realtime + fastMsec : 0;
	clc.giveUpAt = giveUpMsec > 0 ? cls.realtime + giveUpMsec : 0;
	Q_strncpyz( clc.expectedFingerprint, expectedFingerprint ? expectedFingerprint : "",
		sizeof( clc.expectedFingerprint ) );
	CL_ConnectSend();
}

// a test build's alone (OMNIFRAG_TEST_BUILD): players join by code, whose
// answer is signed, and a release's or a site's web build hasn't it
#if defined( __EMSCRIPTEN__ ) && defined( OMNIFRAG_TEST_BUILD )
/*
================
CL_RtcConnect_f

rtc_connect <path>: a connect through the browser (P7), from the console or
the command line alone: game code's text can't run it (Cmd_ExecuteString),
as it checks no answer's signature and expects no key. The page opens a
WebRTC connection and posts its offer to the path, on the page's own
server, which answers with the server's gateway's; the connect then goes
over that connection as over UDP. For tests that play the rendezvous's
part themselves: players join by code, whose answer comes through the
rendezvous
================
*/
static void CL_RtcConnect_f( void ) {
	const char	*path = Cmd_Argv( 1 );
	netadr_t	adr;
	char		name[NET_ADDRSTRMAXLEN];

	if ( Cmd_Argc() != 2 || path[0] != '/' || path[1] == '/' ) {
		Com_Printf( "usage: rtc_connect <path on this page's own server>\n" );
		return;
	}
	// opened first: the connect's start closes the one before
	if ( !NET_WebOpen( path, &adr ) ) {
		Com_Printf( "This browser can't connect to servers: it has no WebRTC.\n" );
		return;
	}
	// reconnect needs a new connection, so it has nothing to go back to
	cl_reconnectAddress[0] = '\0';
	cl_reconnectExpected[0] = '\0';
	Q_strncpyz( name, NET_AdrToString( adr ), sizeof( name ) );
	CL_ConnectBegin( name );
	clc.serverAddress = adr;
	CL_ConnectSend();
}
#endif

#define MAX_RCON_MESSAGE 1024

/*
==================
CL_CompleteRcon
==================
*/
static void CL_CompleteRcon( char *args, int argNum )
{
	if( argNum == 2 )
	{
		// Skip "rcon "
		char *p = Com_SkipTokens( args, 1, " " );

		if( p > args )
			Field_CompleteCommand( p, qtrue, qtrue );
	}
}

/*
==================
CL_CompletePlayerName
==================
*/
static void CL_CompletePlayerName( char *args, int argNum )
{
	if( argNum == 2 )
	{
		char		names[MAX_CLIENTS][MAX_NAME_LENGTH];
		const char	*namesPtr[MAX_CLIENTS];
		int			i;
		int			clientCount;
		int			nameCount;
		const char *info;
		const char *name;

		//configstring
		info = CL_ExtConfigString( CS_SERVERINFO );
		clientCount = atoi( Info_ValueForKey( info, "sv_maxclients" ) );

		nameCount = 0;

		for( i = 0; i < clientCount; i++ ) {
			if( i == clc.clientNum )
				continue;

			info = cl.gameState.stringData + cl.gameState.stringOffsets[CS_PLAYERS+i];

			name = Info_ValueForKey( info, "n" );
			if( name[0] == '\0' )
				continue;
			Q_strncpyz( names[nameCount], name, sizeof(names[nameCount]) );
			Q_CleanStr( names[nameCount] );

			namesPtr[nameCount] = names[nameCount];
			nameCount++;
		}
		qsort( (void*)namesPtr, nameCount, sizeof( namesPtr[0] ), Com_strCompare );

		Field_CompletePlayerName( namesPtr, nameCount );
	}
}

/*
=====================
CL_Rcon_f

  Send the rest of the command line over as
  an unconnected command.
=====================
*/
void CL_Rcon_f( void ) {
	char	message[MAX_RCON_MESSAGE];
	netadr_t	to;

	if ( !rcon_client_password->string[0] ) {
		Com_Printf ("You must set 'rconpassword' before\n"
					"issuing an rcon command.\n");
		return;
	}

	message[0] = -1;
	message[1] = -1;
	message[2] = -1;
	message[3] = -1;
	message[4] = 0;

	Q_strcat (message, MAX_RCON_MESSAGE, "rcon ");

	Q_strcat (message, MAX_RCON_MESSAGE, rcon_client_password->string);
	Q_strcat (message, MAX_RCON_MESSAGE, " ");

	// https://zerowing.idsoftware.com/bugzilla/show_bug.cgi?id=543
	Q_strcat (message, MAX_RCON_MESSAGE, Cmd_Cmd()+5);

	if ( clc.state >= CA_CONNECTED ) {
		to = clc.netchan.remoteAddress;
	} else {
		if (!strlen(rconAddress->string)) {
			Com_Printf ("You must either be connected,\n"
						"or set the 'rconAddress' cvar\n"
						"to issue rcon commands\n");

			return;
		}
		NET_StringToAdr (rconAddress->string, &to, NA_UNSPEC);
		if (to.port == 0) {
			to.port = BigShort (PORT_SERVER);
		}
	}
	
	NET_SendPacket (NS_CLIENT, strlen(message)+1, message, to);
	cls.rconAddress = to;
	cls.rconTime = cls.realtime;
}

/*
=================
CL_SendPureChecksums
=================
*/
void CL_SendPureChecksums( void ) {
	char cMsg[MAX_INFO_VALUE];

	// if we are pure we need to send back a command with our referenced pk3 checksums
	Com_sprintf(cMsg, sizeof(cMsg), "cp %d %s", cl.serverId, FS_ReferencedPakPureChecksums());

	CL_AddReliableCommand(cMsg, qfalse);
}

/*
=================
CL_ResetPureClientAtServer
=================
*/
void CL_ResetPureClientAtServer( void ) {
	CL_AddReliableCommand("vdr", qfalse);
}

/*
=================
CL_Vid_Restart_f

Restart the video subsystem

we also have to reload the UI and CGame because the renderer
doesn't know what graphics to reload
=================
*/
void CL_Vid_Restart_f( void ) {

	// Settings may have changed so stop recording now
	if( CL_VideoRecording( ) ) {
		CL_CloseAVI( );
	}

	// the restart, and cgame's load again, is one long frame with nothing
	// sent: a connection that would take it as gone is told first
	NET_ConnectionBusy( clc.serverAddress, CL_LOAD_BUSY_SECONDS );

	if(clc.demorecording)
		CL_StopRecord_f();

	// don't let them loop during the restart
	S_StopAllSounds();

	if(!FS_ConditionalRestart(clc.checksumFeed, qtrue))
	{
		// shutdown the UI
		CL_ShutdownUI();
		// shutdown the CGame
		CL_ShutdownCGame();
		// shutdown the renderer and clear the renderer interface
#ifdef __EMSCRIPTEN__
		// but keep the window: the page decides the canvas's size, and a new
		// window loses browser fullscreen until the next click
		if ( cls.rendererStarted )
			Hooks_RendererStopping( qfalse );
		if ( re.Shutdown )
			re.Shutdown( qfalse );
#else
		if ( cls.rendererStarted )
			Hooks_RendererStopping( qtrue );
		CL_ShutdownRef();
#endif

		// then free their memory, which they read as they shut down
		// if not running a server clear the whole hunk
		if(com_sv_running->integer)
		{
			// clear all the client data on the hunk
			Hunk_ClearToMark();
		}
		else
		{
			// clear the whole hunk
			Hunk_Clear();
			// and the collision map the cgame loaded on it, which it
			// would otherwise find still loaded and use from freed memory
			CM_ClearMap();
		}
		// client is no longer pure until new checksums are sent
		CL_ResetPureClientAtServer();
		// clear pak references
		FS_ClearPakReferences( FS_UI_REF | FS_CGAME_REF );
		// reinitialize the filesystem if the game directory or checksum has changed

		cls.rendererStarted = qfalse;
		cls.uiStarted = qfalse;
		cls.cgameStarted = qfalse;
		cls.soundRegistered = qfalse;

		// unpause so the cgame definitely gets a snapshot and renders a frame
		Cvar_Set("cl_paused", "0");

		// initialize the renderer interface
		CL_InitRef();

		// startup all the client stuff
		CL_StartHunkUsers(qfalse);

		// start the cgame if connected
		if(clc.state > CA_CONNECTED && clc.state != CA_CINEMATIC)
		{
			// a frozen demo starts the cgame again on the moment it shows
			clc.frozenDemoRestart = clc.demoplaying && cl_freezeDemo->integer && cl.snap.valid;
			cls.cgameStarted = qtrue;
			CL_InitCGame();
			// send pure checksums
			CL_SendPureChecksums();
		}
	}
}

/*
=================
CL_Snd_Restart

Restart the sound subsystem
=================
*/
void CL_Snd_Shutdown(void)
{
	S_Shutdown();
	cls.soundStarted = qfalse;
}

/*
=================
CL_Snd_Restart_f

Restart the sound subsystem
The cgame and game must also be forced to restart because
handles will be invalid
=================
*/
void CL_Snd_Restart_f(void)
{
	CL_Snd_Shutdown();
	// sound will be reinitialized by vid_restart
	CL_Vid_Restart_f();
}


/*
==================
CL_PK3List_f
==================
*/
void CL_OpenedPK3List_f( void ) {
	Com_Printf("Opened PK3 Names: %s\n", FS_LoadedPakNames());
}

/*
==================
CL_PureList_f
==================
*/
void CL_ReferencedPK3List_f( void ) {
	Com_Printf("Referenced PK3 Names: %s\n", FS_ReferencedPakNames());
}

/*
==================
CL_Configstrings_f
==================
*/
void CL_Configstrings_f( void ) {
	int		i;
	int		ofs;

	if ( clc.state != CA_ACTIVE ) {
		Com_Printf( "Not connected to a server.\n");
		return;
	}

	for ( i = 0 ; i < MAX_CONFIGSTRINGS ; i++ ) {
		ofs = cl.gameState.stringOffsets[ i ];
		if ( !ofs ) {
			continue;
		}
		Com_Printf( "%4i: %s\n", i, cl.gameState.stringData + ofs );
	}
}

/*
==============
CL_Clientinfo_f
==============
*/
void CL_Clientinfo_f( void ) {
	Com_Printf( "--------- Client Information ---------\n" );
	Com_Printf( "state: %i\n", clc.state );
	Com_Printf( "Server: %s\n", clc.servername );
	Com_Printf ("User info settings:\n");
	Info_Print( Cvar_InfoString( CVAR_USERINFO ) );
	Com_Printf( "--------------------------------------\n" );
}


//====================================================================

/*
=================
CL_JoinWithOwnVersions

On a non-pure server, which takes any paks, when every pak that couldn't
be downloaded is one the player has another version of under its name,
the player joins with their own, as stock ioquake3 does with the game's
own paks, which it never downloads. They aren't asked for again for the
rest of that server's connection (FS_PlayOwnVersions), and a note names
them once the player is in the game. Returns whether the join goes on
=================
*/
static qboolean CL_JoinWithOwnVersions( void ) {
	char	names[MAX_STRING_CHARS];
	int		i, count = clc.downloadOwnVersionCount;

	// any other failure, or more than were kept, refuses the join
	if ( cl_connectedToPureServer || count < clc.downloadFailed ||
		!FS_PlayOwnVersions( clc.downloadOwnVersions, count ) ) {
		return qfalse;
	}

	names[0] = '\0';
	for ( i = 0; i < count; i++ ) {
		if ( i ) {
			Q_strcat( names, sizeof( names ), i == count - 1 ? " and " : ", " );
		}
		Q_strcat( names, sizeof( names ), COM_SkipPath( clc.downloadOwnVersions[i].name ) );
	}
	cls.ownVersionsServer = clc.serverAddress;
	Com_sprintf( cls.ownVersionsNote, sizeof( cls.ownVersionsNote ), "Joined with your own %s; the server's version%s "
		"couldn't be downloaded", names, count == 1 ? "" : "s" );
	// nothing failed after all, for the facts the extensions read too
	*clc.downloadFailures = 0;
	clc.downloadFailed = clc.downloadFailuresUnlisted = 0;
	return qtrue;
}

/*
=================
CL_DownloadsComplete

Called when all downloading has been completed
=================
*/
void CL_DownloadsComplete( void ) {
	CL_ContentClearProgress();

	// what follows, the filesystem's and renderer's restarts and the map's
	// load, is one long frame with nothing sent: a connection that would
	// take it as gone is told first
	NET_ConnectionBusy( clc.serverAddress, CL_LOAD_BUSY_SECONDS );

	// a pak the server uses is still missing: say which, and why, all at
	// once, keeping the ones that did arrive for the next connect. A title,
	// then a line each, which the error screen shows as lines. Unless the
	// player has their own version of each and the server isn't pure
	if ( clc.downloadFailed && !CL_JoinWithOwnVersions() ) {
		if ( clc.downloadRestart ) {
			clc.downloadRestart = qfalse;
			FS_Restart( clc.checksumFeed );
		}
		Com_Error( ERR_DROP, "%s%s%s", clc.downloadFailed == 1 ? "Couldn't download one of the server's paks" :
			va( "Couldn't download %d of the server's paks", clc.downloadFailed ), clc.downloadFailures,
			clc.downloadFailuresUnlisted ? va( "\nand %d more", clc.downloadFailuresUnlisted ) : "" );
	}

#ifdef USE_HTTP
	// if we downloaded with HTTP
	if(clc.httpUsed) {
		clc.httpUsed = qfalse;
		if( clc.disconnectedForHttpDownload ) {
			if(clc.downloadRestart) {
				FS_Restart(clc.checksumFeed);
				clc.downloadRestart = qfalse;
			}
			clc.disconnectedForHttpDownload = qfalse;
			CL_Reconnect_f();
			return;
		}
	}
#endif

	// if we downloaded files we need to restart the file system
	if (clc.downloadRestart) {
		clc.downloadRestart = qfalse;

		FS_Restart(clc.checksumFeed); // We possibly downloaded a pak, restart the file system to load it
	}

	// a download from the server holds the client until it says it's done,
	// whether or not a pak came of it, while a pak copied from an installed
	// one needs only the restart (download-protocol.md section 6.5)
	if ( clc.downloadHeld ) {
		// inform the server so we get new gamestate info
		CL_AddReliableCommand("donedl", qfalse);
		clc.doneDownloadTime = cls.realtime;

		// by sending the donedl command we request a new gamestate
		// so we don't want to load stuff yet
		return;
	}

	// let the client game init and load data
	clc.state = CA_LOADING;

	// Pump the loop, this may change gamestate!
	Com_EventLoop();

	// if the gamestate was changed by calling Com_EventLoop
	// then we loaded everything already and we don't want to do it again.
	if ( clc.state != CA_LOADING ) {
		return;
	}

	// starting to load a map so we get out of full screen ui mode
	Cvar_Set("r_uiFullScreen", "0");

	// flush client memory and start loading stuff
	// this will also (re)load the UI
	// if this is a local client then only the client part of the hunk
	// will be cleared, note that this is done after the hunk mark has been set
	CL_FlushMemory();

	// initialize the CGame
	cls.cgameStarted = qtrue;
	CL_InitCGame();

	// set pure checksums
	CL_SendPureChecksums();

	CL_WritePacket();
	CL_WritePacket();
	CL_WritePacket();
}

/*
=================
CL_AddDownloadFailure

Notes a pak that couldn't be downloaded, for CL_DownloadsComplete to list
under its title, on a line of its own, each after a newline: for one of
the game's own paks, which to add; for one the player has another version
of under its name, that the server's is different, keeping it for
CL_JoinWithOwnVersions; otherwise the server's name for it; and why.
httpStatus is the HTTP status sv_dlURL's site answered with, or 0: "not
found" says it all, so the URL is left to the console's warning
=================
*/
void CL_AddDownloadFailure( const char *name, unsigned int checksum, const char *reason, int httpStatus ) {
	char		why[MAX_STRING_CHARS], retail[MAX_QPATH];
	const char	*line;
	int			length = 0;
	qboolean	notFound = httpStatus == 404 || httpStatus == 410;
	qboolean	own = FS_InstalledPakNamed( name );

	// a server's refusal runs over several lines
	for ( ; *reason && length < (int)sizeof( why ) - 1; reason++ ) {
		if ( *reason == '\n' || *reason == '\r' || *reason == '\t' || *reason == ' ' ) {
			if ( length > 0 && why[length - 1] != ' ' ) {
				why[length++] = ' ';
			}
		} else {
			why[length++] = *reason;
		}
	}
	while ( length > 0 && why[length - 1] == ' ' ) {
		length--;
	}
	why[length] = '\0';

	Com_Printf( S_COLOR_YELLOW "WARNING: couldn't download %s: %s\n", name, why );

	if ( FS_RetailPakChecksum( name, checksum, retail, sizeof( retail ) ) ) {
		line = va( "\n%s is a retail game file: add %s from your own copy of the game.", name, retail );
	} else if ( own ) {
		line = notFound ?
			va( "\nThe server uses a different version of %s than yours, and its download site doesn't have it.", name ) :
			va( "\nThe server uses a different version of %s than yours, and it couldn't be downloaded: %s", name, why );
	} else {
		line = va( "\n%s: %s", name, notFound ? "the server's download site doesn't have it" : why );
	}
	if ( own && clc.downloadOwnVersionCount < MAX_OWN_VERSIONS ) {
		missingPak_t	*pak = &clc.downloadOwnVersions[clc.downloadOwnVersionCount++];

		Q_strncpyz( pak->name, name, sizeof( pak->name ) );
		pak->checksum = checksum;
	}
	clc.downloadFailed++;
	if ( strlen( clc.downloadFailures ) + strlen( line ) < sizeof( clc.downloadFailures ) ) {
		Q_strcat( clc.downloadFailures, sizeof( clc.downloadFailures ), line );
	} else {
		clc.downloadFailuresUnlisted++;
	}
}

static qboolean CL_EndDownload( const char *failure );
static qboolean CL_CacheName( char *gamedir, char *name, char *why, int whySize );

/*
=================
CL_InitDownload
=================
*/
static void CL_InitDownload( const char *remoteName, const char *localName, unsigned int checksum ) {
	Q_strncpyz ( clc.downloadRemoteName, remoteName, sizeof(clc.downloadRemoteName) );
	Q_strncpyz ( clc.downloadName, localName, sizeof(clc.downloadName) );
	clc.downloadChecksum = checksum;
	Com_sprintf( clc.downloadTempName, sizeof(clc.downloadTempName), "%s.tmp", localName );

	// Set so UI gets access to it
	Cvar_Set( "cl_downloadName", localName );
	Cvar_Set( "cl_downloadSize", "0" );
	Cvar_Set( "cl_downloadCount", "0" );
	Cvar_SetValue( "cl_downloadTime", cls.realtime );

	clc.downloadBlock = 0; // Starting new file
	clc.downloadCount = 0;
	clc.downloadSize = 0;
}

/*
=================
CL_CloseDownload

The download's transfer stopped and its file closed, tmp, if not NULL,
getting the file's OS path
=================
*/
static void CL_CloseDownload( char *tmp, int size ) {
#ifdef USE_HTTP
	CL_HTTP_CancelDownload();
#endif
	if ( clc.download ) {
		FS_FCloseFile( clc.download );
		clc.download = 0;
	}
	if ( tmp ) {
		Q_strncpyz( tmp, FS_BaseDir_BuildOSPath( Cvar_VariableString( "fs_homedatapath" ), clc.downloadTempName ),
			size );
	}
}

/*
=================
CL_BeginDownload

Requests a file to download from the server.  Stores it in the current
game directory.
=================
*/
static void CL_BeginDownload( const char *remoteName ) {
	CL_AddReliableCommand(va("download %s", remoteName), qfalse);
	clc.downloadRequest = clc.reliableSequence;
}

/*
=================
CL_ServerSendsDownloads

Whether the server sends files itself, and the client may ask it to
=================
*/
static qboolean CL_ServerSendsDownloads( void ) {
	return ( clc.sv_allowDownload & DLF_ENABLE ) && !( clc.sv_allowDownload & DLF_NO_UDP ) &&
		!( cl_allowDownload->integer & DLF_NO_UDP );
}

#ifdef USE_HTTP
/*
=================
CL_StartHttpDownload

The HTTP transfer into clc.download, from remoteURL
=================
*/
static void CL_StartHttpDownload( const char *remoteURL ) {
	// first, since remoteURL may be in va()'s buffers, which the backend
	// uses too
	Q_strncpyz(clc.downloadURL, remoteURL, sizeof(clc.downloadURL));
	Com_Printf("URL: %s\n", clc.downloadURL);

	CL_HTTP_BeginDownload(clc.downloadURL);
	clc.httpUsed = qtrue;
	clc.downloadHTTP = qtrue;
}

/*
=================
CL_BeginHttpDownload

Returns whether the download began; if not, it's noted as failed
=================
*/
static qboolean CL_BeginHttpDownload( const char *remoteURL ) {
	clc.download = FS_BaseDir_FOpenFileWrite_HomeData(clc.downloadTempName);
	if(!clc.download) {
		CL_EndDownload(va("couldn't create %s", clc.downloadTempName));
		return qfalse;
	}

	CL_StartHttpDownload(remoteURL);

	// a negotiated connection stays, whatever bit 8 says (download-protocol.md
	// section 9.1, step 5)
	if(!(clc.sv_allowDownload & DLF_NO_DISCONNECT) && !(clc.ofx & OFX_CONTENT) &&
		!clc.disconnectedForHttpDownload) {

		CL_AddReliableCommand("disconnect", qtrue);
		CL_WritePacket();
		CL_WritePacket();
		CL_WritePacket();
		clc.disconnectedForHttpDownload = qtrue;
	}
	return qtrue;
}

/*
=================
CL_DownloadAddressAllowed

Whether the client may fetch a download from an address: one on the
public internet, or one on a private network, such as a LAN or loopback,
when the server it's connected to is on one too. So a server on the
internet can't send its players' downloads to their own networks
=================
*/
qboolean CL_DownloadAddressAllowed( const netadr_t *adr ) {
	return NET_AdrReachableFrom( adr, NET_AdrScope( &clc.serverAddress ) );
}

/*
=================
CL_CheckDownloadURL

Whether sv_dlURL may be used: an http or https URL whose host, as it
resolves now, the client may fetch from. The HTTP backends check each
address they connect to as well, at every redirect, since a name may
resolve to another address by then. If not, why says why
=================
*/
static qboolean CL_CheckDownloadURL( const char *url, char *why, int size ) {
	char		host[MAX_OSPATH];
	const char	*start, *end, *at;
	netadr_t	adr;

	if ( !Q_stricmpn( url, "http://", 7 ) ) {
		start = url + 7;
	} else if ( !Q_stricmpn( url, "https://", 8 ) ) {
		start = url + 8;
	} else {
		Q_strncpyz( why, "it isn't an http or https URL", size );
		return qfalse;
	}
	end = start + strcspn( start, "/?#" );
	for ( at = start; at < end; at++ ) {
		if ( *at == '@' ) {
			start = at + 1;		// past a user name and password
		}
	}
	if ( end <= start || end - start >= (int)sizeof( host ) ) {
		Q_strncpyz( why, "it has no host", size );
		return qfalse;
	}
	Q_strncpyz( host, start, end - start + 1 );

	// a name that doesn't resolve fails in the backend, which says so
	if ( !NET_StringToAdr( host, &adr, NA_UNSPEC ) ) {
		return qtrue;
	}
	if ( !CL_DownloadAddressAllowed( &adr ) ) {
		Com_sprintf( why, size, "it leads to %s, on a private network, and this server isn't on one",
			NET_AdrToString( adr ) );
		return qfalse;
	}
	// the fast download's web lane skips it (CL_WebLaneUsable), though
	// what the fast download fails may still come from it by name
	clc.downloadURLOwn = NET_CompareBaseAdr( adr, clc.serverAddress );
	if ( clc.downloadURLOwn && ( clc.ofx & OFX_CONTENT ) ) {
		Com_Printf( "Not downloading from sv_dlURL %s beside the fast download: it's the game server's own "
			"address, whose uplink the fast download uses already\n", url );
	}
	return qtrue;
}

/*
=================
CL_DownloadByHTTP

Whether the next file comes from the server's sv_dlURL; with quiet, without
the warnings about the settings that rule it out
=================
*/
static qboolean CL_DownloadByHTTP( qboolean quiet ) {
	if(!(cl_allowDownload->integer & DLF_NO_REDIRECT)) {
		if(clc.sv_allowDownload & DLF_NO_REDIRECT) {
			if(!quiet)
				Com_Printf("WARNING: server does not "
					"allow download redirection "
					"(sv_allowDownload is %d)\n",
					clc.sv_allowDownload);
		}
		else if(!*clc.sv_dlURL) {
			if(!quiet)
				Com_Printf("WARNING: server allows "
					"download redirection, but does not "
					"have sv_dlURL set\n");
		}
		else if(CL_HTTP_Available()) {
			// once a connection, saying so once
			if(!clc.downloadURLChecked) {
				char why[MAX_STRING_CHARS];

				clc.downloadURLChecked = CL_CheckDownloadURL(clc.sv_dlURL, why, sizeof(why)) ? 1 : -1;
				if(clc.downloadURLChecked < 0) {
					Com_Printf(S_COLOR_YELLOW "WARNING: not downloading from sv_dlURL %s: %s\n",
						clc.sv_dlURL, why);
				}
			}
			return clc.downloadURLChecked > 0;
		}
	}
	else if(!(clc.sv_allowDownload & DLF_NO_REDIRECT) && !quiet) {
		Com_Printf("WARNING: server allows download "
			"redirection, but it disabled by client "
			"configuration (cl_allowDownload is %d)\n",
			cl_allowDownload->integer);
	}
	return qfalse;
}

/*
=================
CL_WebLaneUsable

Whether the fast download's web lane may take paks from sv_dlURL: when the
classic download would, but not from a host that resolves to the game
server's own address, whose uplink the fast download uses already
(download-protocol.md section 9.1, step 5)
=================
*/
qboolean CL_WebLaneUsable( void ) {
	return CL_DownloadByHTTP( qtrue ) && !clc.downloadURLOwn;
}

/*
=================
CL_WebLaneBegin

The web lane's download of one pak from url, into the temporary file a
classic download uses, connected whatever bit 8 says; whether it began
=================
*/
qboolean CL_WebLaneBegin( const char *url, const char *gameDir, const char *name, unsigned int checksum ) {
	char	remote[MAX_OSPATH];

	Com_sprintf( remote, sizeof( remote ), "%s/%s.pk3", gameDir, name );
	CL_InitDownload( remote, remote, checksum );
	clc.download = FS_BaseDir_FOpenFileWrite_HomeData( clc.downloadTempName );
	if ( !clc.download ) {
		Com_Printf( S_COLOR_YELLOW "WARNING: couldn't create %s\n", clc.downloadTempName );
		CL_ClearDownloadName();
		return qfalse;
	}
	CL_StartHttpDownload( url );
	clc.downloadLane = qtrue;
	return qtrue;
}

/*
=================
CL_WebLaneEnd

Ends the web lane's download: the transfer stopped and the file closed,
temp getting its OS path, for the lane to check and store; with temp
NULL, the file is removed
=================
*/
void CL_WebLaneEnd( char *temp, int tempSize ) {
	CL_CloseDownload( temp, tempSize );
	// CL_Disconnect may have removed it and cleared its name
	if ( !temp && *clc.downloadTempName ) {
		FS_BaseDir_Remove_HomeData( clc.downloadTempName );
	}
	clc.downloadHTTP = qfalse;
	clc.downloadLane = qfalse;
	CL_ClearDownloadName();
}
#else
qboolean CL_WebLaneUsable( void ) {
	return qfalse;
}

qboolean CL_WebLaneBegin( const char *url, const char *gameDir, const char *name, unsigned int checksum ) {
	return qfalse;
}

void CL_WebLaneEnd( char *temp, int tempSize ) {
}
#endif /* USE_HTTP */

/*
=================
CL_BeginPakDownload

Starts downloading one of the paks the server listed. Returns whether it
began; if not, it's noted as failed
=================
*/
static qboolean CL_BeginPakDownload( const char *remoteName, const char *localName, unsigned int checksum ) {
	char	gamedir[MAX_QPATH], name[MAX_QPATH], why[MAX_STRING_CHARS];

	CL_InitDownload( remoteName, localName, checksum );
	// one the content cache can't keep isn't downloaded
	if ( !CL_CacheName( gamedir, name, why, sizeof( why ) ) ) {
		CL_EndDownload( why );
		return qfalse;
	}
#ifdef USE_HTTP
	if ( !clc.downloadUDPOnly && CL_DownloadByHTTP( qfalse ) ) {
		Cvar_Set( "cl_downloadSource", "web" );
		return CL_BeginHttpDownload( va( "%s/%s", clc.sv_dlURL, remoteName ) );
	}
#endif
	Cvar_Set( "cl_downloadSource", "classic" );
	if ( cl_allowDownload->integer & DLF_NO_UDP ) {
		CL_EndDownload( va( "UDP downloads are disabled on your client (cl_allowDownload is %d)",
			cl_allowDownload->integer ) );
		return qfalse;
	}
	CL_BeginDownload( remoteName );
	return qtrue;
}

/*
=================
CL_StartDownloads

Starts the next download in the list, passing over those that can't
begin, or when there's none left, ends the downloads
=================
*/
/*
=================
CL_NextListedPak

Takes the first pak off clc.downloadList, as FS_ComparePaks writes it:
@remotename@localname@checksum@remotename@localname@checksum, and so on,
the checksum in hex. What's left starts at its '@'. qfalse when there's
none, or the list is malformed, which empties it
=================
*/
static qboolean CL_NextListedPak( char *remote, int remoteSize, char *local, int localSize, unsigned int *checksum ) {
	char	*s = clc.downloadList, *r, *l, *c;

	if ( *s == '@' )
		s++;
	r = s;
	if ( !*r || (s = strchr( s, '@' )) == NULL ) {
		*clc.downloadList = 0;
		return qfalse;
	}
	*s++ = 0;
	l = s;
	if ( (s = strchr( s, '@' )) == NULL ) {
		*clc.downloadList = 0;
		return qfalse;
	}
	*s++ = 0;
	c = s;
	s = c + strcspn( c, "@" );

	Q_strncpyz( remote, r, remoteSize );
	Q_strncpyz( local, l, localSize );
	*checksum = strtoul( c, NULL, 16 );

	// move over the rest
	memmove( clc.downloadList, s, strlen( s ) + 1 );
	return qtrue;
}

/*
=================
CL_StartDownloads

Starts the next download in the list, passing over those that can't
begin, or when there's none left, ends the downloads
=================
*/
static void CL_StartDownloads( void ) {
	char			remoteName[MAX_OSPATH], localName[MAX_OSPATH];
	unsigned int	sum;

	while ( CL_NextListedPak( remoteName, sizeof( remoteName ), localName, sizeof( localName ), &sum ) ) {
		if ( CL_BeginPakDownload( remoteName, localName, sum ) ) {
			return;
		}
	}

	CL_DownloadsComplete();
}

/*
=================
CL_StartClassicDownloads
=================
*/
void CL_StartClassicDownloads( void ) {
	if ( *clc.downloadList ) {
		Cvar_Set( "cl_downloadState", "classic" );
	}
	CL_StartDownloads();
}

/*
=================
CL_CacheName

The download's name in the content cache, from the server's for it
("<game>/<name>.pk3"): its game directory and name, without .pk3; if the
cache can't keep it, qfalse and why
=================
*/
static qboolean CL_CacheName( char *gamedir, char *name, char *why, int whySize ) {
	char	*slash;

	Q_strncpyz( gamedir, clc.downloadRemoteName, MAX_QPATH );
	slash = strchr( gamedir, '/' );
	if ( !slash ) {
		Com_sprintf( why, whySize, "%s names no game directory", clc.downloadRemoteName );
		return qfalse;
	}
	*slash = '\0';
	COM_StripExtension( slash + 1, name, MAX_QPATH );
	if ( !Content_Cache_ValidName( gamedir, name ) ) {
		Com_sprintf( why, whySize, "the content cache can't keep a pak named %s", clc.downloadRemoteName );
		return qfalse;
	}
	return qtrue;
}

// how the pak downloading comes: from sv_dlURL, in a build with HTTP
// downloads (USE_HTTP; the web's has none), or the game's own UDP
static contentSource_t CL_DownloadSource( void ) {
#ifdef USE_HTTP
	return clc.downloadHTTP ? SOURCE_HTTP : SOURCE_UDP;
#else
	return SOURCE_UDP;
#endif
}

/*
=================
CL_StoreDownload

Puts the pak just downloaded, the file tmp, into the content cache, under
the server's name for it and its checksum; if not, why. One the server's
content manifest gives a hash for must have that hash, or it would never
be mounted, and come again at every gamestate (download-protocol.md
section 9.1, step 3)
=================
*/
static qboolean CL_StoreDownload( const char *tmp, char *why, int whySize ) {
	char		gamedir[MAX_QPATH], name[MAX_QPATH];
	const byte	*hash;
	byte		sha256[SHA256_DIGEST_SIZE];
	int64_t		size;

	if ( !CL_CacheName( gamedir, name, why, whySize ) ) {
		return qfalse;
	}
	hash = FS_ServerPakHash( gamedir, name, clc.downloadChecksum );
	if ( !hash ) {
		return Content_Cache_Store( tmp, gamedir, name, clc.downloadChecksum,
			CL_DownloadSource(), why, whySize );
	}
	if ( !Content_HashFile( tmp, sha256, &size ) ) {
		Com_sprintf( why, whySize, "%s couldn't be read", clc.downloadRemoteName );
		return qfalse;
	}
	if ( memcmp( sha256, hash, SHA256_DIGEST_SIZE ) ) {
		Com_sprintf( why, whySize, "%s has the server's checksum, but not the hash its content manifest gives",
			clc.downloadRemoteName );
		return qfalse;
	}
	return Content_Cache_StoreHashed( tmp, sha256, gamedir, name, clc.downloadChecksum,
		CL_DownloadSource(), why, whySize );
}

/*
=================
CL_EndDownload

The file downloading has ended, failure NULL if it arrived whole. Keeps it
if it's the pak the server listed, checked, in the content cache, which
mounts it for the servers that reference it, or deletes it and notes why.
A failed web download is asked of the game server instead, where it sends
files and the client is still connected, unless it arrived whole and the
cache couldn't keep it, or was too large for the cache
(CL_CheckDownloadSize). Returns whether that download is under way
=================
*/
static qboolean CL_EndDownload( const char *failure ) {
	char	why[MAX_STRING_CHARS], remoteName[MAX_OSPATH], localName[MAX_OSPATH], tmp[MAX_OSPATH];
	int		httpStatus = 0;

	if ( !*clc.downloadName ) {
		return qfalse;
	}
	// the reason may be in va()'s buffers, or a server message's
	if ( failure ) {
		Q_strncpyz( why, failure, sizeof( why ) );
		failure = why;
	}
	CL_CloseDownload( tmp, sizeof( tmp ) );
	if ( !failure && !FS_CompareZipChecksum( tmp, clc.downloadChecksum ) ) {
		failure = "the file isn't the pak the server has: its checksum doesn't match";
	}
	if ( !failure && !CL_StoreDownload( tmp, why, sizeof( why ) ) ) {
		failure = why;
#ifdef USE_HTTP
		// the same again from the game server wouldn't be kept either
		clc.downloadHTTP = qfalse;
#endif
	}
	if ( !failure ) {
		clc.downloadRestart = qtrue;
		clc.downloadHeld = qtrue;
	} else {
		FS_BaseDir_Remove_HomeData( clc.downloadTempName );
	}

#ifdef USE_HTTP
	if ( failure && clc.downloadHTTP && CL_ServerSendsDownloads() && !clc.disconnectedForHttpDownload ) {
		Com_Printf( S_COLOR_YELLOW "WARNING: couldn't download %s from sv_dlURL: %s; asking the game server for it\n",
			clc.downloadRemoteName, failure );
		clc.downloadHTTP = qfalse;
		Q_strncpyz( remoteName, clc.downloadRemoteName, sizeof( remoteName ) );
		Q_strncpyz( localName, clc.downloadName, sizeof( localName ) );
		CL_InitDownload( remoteName, localName, clc.downloadChecksum );
		CL_BeginDownload( remoteName );
		return qtrue;
	}
	httpStatus = clc.downloadHTTP ? clc.downloadHTTPStatus : 0;
	clc.downloadHTTP = qfalse;
#endif
	if ( failure ) {
		CL_AddDownloadFailure( clc.downloadRemoteName, clc.downloadChecksum, failure, httpStatus );
	}

	CL_ClearDownloadName();
	return qfalse;
}

/*
=================
CL_NextDownload

A download completed
=================
*/
void CL_NextDownload( void ) {
#ifdef USE_HTTP
	if ( clc.downloadLane ) {
		CL_ContentWebEnded( NULL );
		return;
	}
#endif
	if ( !CL_EndDownload( NULL ) ) {
		CL_StartDownloads();
	}
}

/*
=================
CL_DownloadFailed

A download failed, or the server refused it, for the reason given. The
rest of the list is downloaded still
=================
*/
void CL_DownloadFailed( const char *reason ) {
#ifdef USE_HTTP
	if ( clc.downloadLane ) {
		CL_ContentWebEnded( reason );
		return;
	}
#endif
	if ( !CL_EndDownload( reason ) ) {
		CL_StartDownloads();
	}
}

/*
=================
CL_CheckDownloadSize

Once the server or sv_dlURL has given the download's size: a pak larger
than the content cache keeps would go at the next start and be downloaded
again each time, so it's stopped, the part received deleted, and the rest
of the list downloaded. Returns whether it goes on
=================
*/
qboolean CL_CheckDownloadSize( void ) {
	char	why[MAX_STRING_CHARS];

	if ( clc.downloadSize <= 0 || Content_Cache_PakFits( clc.downloadSize, why, sizeof( why ) ) ) {
		return qtrue;
	}
#ifdef USE_HTTP
	if ( clc.downloadHTTP ) {
		clc.downloadHTTP = qfalse;		// the game server's copy is no smaller
	} else
#endif
	{
		CL_AddReliableCommand( "stopdl", qfalse );
	}
	CL_DownloadFailed( why );
	return qfalse;
}

/*
=================
CL_PrintNeededPaks

Every pak the gamestate references that the client lacks, by name, as
many as the fast path takes at once: clc.downloadList holds only about 20
=================
*/
static void CL_PrintNeededPaks( void ) {
	missingPak_t	missing[64];
	int				count = FS_MissingPaks( missing, ARRAY_LEN( missing ) ), i;

	Com_Printf( "Need paks:" );
	for ( i = 0; i < MIN( count, (int)ARRAY_LEN( missing ) ); i++ ) {
		Com_Printf( " %s", missing[i].name );
	}
	if ( count > (int)ARRAY_LEN( missing ) ) {
		Com_Printf( " and %d more", count - (int)ARRAY_LEN( missing ) );
	}
	Com_Printf( "\n" );
	// a pak the server names by checksum alone is taken only from that
	// server (P473), so one the cache holds from another is fetched again:
	// said, so it isn't taken for a fault
	for ( i = 0; i < MIN( count, (int)ARRAY_LEN( missing ) ); i++ ) {
		if ( !FS_ServerPakHashNamed( missing[i].name, missing[i].checksum ) &&
			Content_Cache_HeldForOthers( missing[i].checksum ) ) {
			Com_Printf( "%s is downloaded again for this server: it didn't send the copy you have, and it "
				"names the pak only by a checksum anyone can copy\n", missing[i].name );
		}
	}
}

// a set of downloads starts with nothing failed and no file under way
static void CL_StartDownloadSet( void ) {
	CL_ClearDownloadName();
	*clc.downloadFailures = 0;
	clc.downloadFailed = clc.downloadFailuresUnlisted = clc.downloadOwnVersionCount = 0;
}

/*
=================
CL_InitDownloads

After receiving a valid game state, we valid the cgame and local zip files here
and determine if we need to download them
=================
*/
void CL_InitDownloads(void) {
  char missingfiles[1024];

  // a new gamestate: what the last one's downloads did is done with
  clc.downloadHeld = qfalse;
  clc.doneDownloadTime = 0;
  clc.downloadUDPOnly = qfalse;
  CL_ContentReset( qfalse );

  if ( !(cl_allowDownload->integer & DLF_ENABLE) )
  {
    // autodownload is disabled on the client
    // but it's possible that some referenced files on the server are missing
    if (FS_ComparePaks( missingfiles, sizeof( missingfiles ), qfalse ) )
    {
      // NOTE TTimo I would rather have that printed as a modal message box
      //   but at this point while joining the game we don't know wether we will successfully join or not
      Com_Printf( "\nWARNING: You are missing some files referenced by the server:\n%s"
                  "You might not be able to join the game\n"
                  "Go to the setting menu to turn on autodownload, or get the file elsewhere\n\n", missingfiles );
    }
  }
  else if ( FS_ComparePaks( clc.downloadList, sizeof( clc.downloadList ) , qtrue ) ) {

    CL_PrintNeededPaks();

		if ( *clc.downloadList ) {
			// the content cache keeps them: none without the room
			if ( !Content_Cache_HasRoom( 0, missingfiles, sizeof( missingfiles ) ) ) {
				Com_Error( ERR_DROP, "Can't download the server's paks: %s", missingfiles );
			}

			// if autodownloading is not enabled on the server
			clc.state = CA_CONNECTED;

			CL_StartDownloadSet();

			// by the fast path from an OmniFrag server, or the classic way
			if ( !CL_ContentStart() ) {
				CL_StartClassicDownloads();
			}
			return;
		}

	}

	// none missing, but those mounted may wait to be checked against the
	// server's content manifest, which can leave some missing
	if ( CL_ContentCheck() ) {
		// as for a download: a map change's gamestate comes while active
		clc.state = CA_CONNECTED;
		CL_StartDownloadSet();
		return;
	}

	CL_DownloadsComplete();
}

/*
=================
CL_CheckDoneDownload

donedl again when no gamestate has come for as long as a connect waits: a
classic server sends a lost one again only on a map change. Ours, which
agreed on extensions (clc.ofx), sends it again itself
(SV_GamestateAwaitingAck), so it isn't asked twice
=================
*/
static void CL_CheckDoneDownload( void ) {
	if ( clc.state != CA_CONNECTED || !clc.doneDownloadTime || clc.ofx ||
		cls.realtime - clc.doneDownloadTime < RETRANSMIT_TIMEOUT ) {
		return;
	}
	Com_Printf( "No gamestate since donedl: asking again\n" );
	CL_AddReliableCommand( "donedl", qfalse );
	clc.doneDownloadTime = cls.realtime;
}

/*
=================
CL_CheckForResend

Resend a connect message if the last one has timed out
=================
*/
void CL_CheckForResend( void ) {
	int		port, wait, i;
	char	info[MAX_INFO_STRING];
	char	data[MAX_INFO_STRING + 10 + EXT_MAX_STRING];
	char	tokens[EXT_MAX_STRING];

	// don't send anything if playing back a demo
	if ( clc.demoplaying ) {
		return;
	}

	// the session's third message, until the server's first packet
	if ( clc.state == CA_CONNECTED && clc.sessionPending ) {
		CL_SessionResend();
		return;
	}

	// resend if we haven't gotten a reply yet
	if ( clc.state != CA_CONNECTING && clc.state != CA_CHALLENGING ) {
		return;
	}

	// a candidate connect's end, with no answer
	if ( clc.giveUpAt && clc.state == CA_CONNECTING && cls.realtime - clc.giveUpAt >= 0 ) {
		CL_Leaving( EXT_LEFT_UNREACHED );
		Com_Error( ERR_DROP, "No address answered, so the connect stopped." );
	}
	// and its fast window, while its routers open; a candidate come due
	// since the last send (connectTime) is sent to at once, not at the next
	// resend
	wait = clc.fastUntil && cls.realtime - clc.fastUntil < 0 ? FAST_RETRANSMIT : RETRANSMIT_TIMEOUT;
	for ( i = 0; clc.state == CA_CONNECTING && i < clc.numCandidates; i++ ) {
		if ( clc.candidates[i].from - clc.connectTime > 0 && cls.realtime - clc.candidates[i].from >= 0 ) {
			wait = 0;
		}
	}
	if ( cls.realtime - clc.connectTime < wait ) {
		return;
	}

	clc.connectTime = cls.realtime;	// for retransmit requests
	clc.connectPacketCount++;


	switch ( clc.state ) {
	case CA_CONNECTING:
		// The challenge request shall be followed by a client challenge so no malicious server can hijack this connection.
		// Add the gamename so the server knows we're running the correct game or can reject the client
		// with a meaningful message, then the extensions this client has, which classic servers don't read.
		// Without a game name the tokens would be read as one, so none are sent
		tokens[0] = '\0';
		if ( *com_gamename->string ) {
			// every extension rides on the session, which needs this
			// device's key: without one, the connect is a classic one
			if ( Com_DeviceKey() ) {
				Com_AppendExtensionToken( tokens, sizeof( tokens ), "ofx", va( "%x", OFX_BUILD ) );
			}
			// fragments the browser's connection carries whole
			if ( clc.serverAddress.type == NA_WEB ) {
				Com_AppendExtensionToken( tokens, sizeof( tokens ), "off", va( "%d", NET_WEB_FRAGMENT_SIZE ) );
			}
		}
		Com_sprintf(data, sizeof(data), "getchallenge %d %s%s", clc.challenge, com_gamename->string, tokens);

		// a candidate connect's to each candidate due, the same challenge:
		// the first to answer is the server
		for ( i = 0; i < ( clc.numCandidates ? clc.numCandidates : 1 ); i++ ) {
			if ( clc.numCandidates && cls.realtime - clc.candidates[i].from < 0 ) {
				continue;
			}
			NET_OutOfBandPrint( NS_CLIENT, clc.numCandidates ? clc.candidates[i].adr : clc.serverAddress, "%s", data );
		}
		break;
		
	case CA_CHALLENGING:
		// sending back the challenge
		port = Cvar_VariableValue ("net_qport");

		// a session's connect carries no userinfo but the keys the server
		// needs before it can open anything: the rest goes sealed in the
		// third message
		if ( clc.ofx & OFX_SESSION ) {
			info[0] = '\0';
		} else {
			Q_strncpyz( info, Cvar_InfoString( CVAR_USERINFO ), sizeof( info ) );
		}
		
#ifdef LEGACY_PROTOCOL
		if(com_legacyprotocol->integer == com_protocol->integer)
			clc.compat = qtrue;

		if(clc.compat)
			Info_SetValueForKey(info, "protocol", va("%i", com_legacyprotocol->integer));
		else
#endif
			Info_SetValueForKey(info, "protocol", va("%i", com_protocol->integer));
		Info_SetValueForKey( info, "qport", va("%i", port ) );
		Info_SetValueForKey( info, "challenge", va("%i", clc.challenge ) );
		
		// what challengeResponse agreed, with its ofv: the server keeps
		// nothing for a challenge, so it knows them only from here
		tokens[0] = '\0';
		if ( clc.challengeTag[0] ) {
			if ( clc.ofx ) {
				Com_AppendExtensionToken( tokens, sizeof( tokens ), "ofx", va( "%x", clc.ofx ) );
			}
			if ( clc.fragmentSize ) {
				Com_AppendExtensionToken( tokens, sizeof( tokens ), "off", va( "%d", clc.fragmentSize ) );
			}
			Com_AppendExtensionToken( tokens, sizeof( tokens ), "ofv", clc.challengeTag );
			// the session's first message, this connect's ephemeral: the
			// same in every resend, until message 2 comes
			if ( clc.ofx & OFX_SESSION ) {
				char	hex[SHA256_HEX_SIZE];

				Com_SHA256Hex( clc.sessionFirst, hex );
				Com_AppendExtensionToken( tokens, sizeof( tokens ), "ofe", hex );
			}
		}
		Com_sprintf( data, sizeof(data), "connect \"%s\"%s", info, tokens );
		NET_OutOfBandData( NS_CLIENT, clc.serverAddress, (byte *) data, strlen ( data ) );
		// the most current userinfo has been sent, so watch for any
		// newer changes to userinfo variables; a session's goes in its third
		// message (CL_SessionAnswer)
		if ( !( clc.ofx & OFX_SESSION ) ) {
			cvar_modifiedFlags &= ~CVAR_USERINFO;
		}
		break;

	default:
		Com_Error( ERR_FATAL, "CL_CheckForResend: bad clc.state" );
	}
}


/*
===================
CL_MotdPacket

===================
*/
void CL_MotdPacket( netadr_t from ) {
#ifdef UPDATE_SERVER_NAME
	char	*challenge;
	char	*info;

	// if not from our server, ignore it
	if ( !NET_CompareAdr( from, cls.updateServer ) ) {
		return;
	}

	info = Cmd_Argv(1);

	// check challenge
	challenge = Info_ValueForKey( info, "challenge" );
	if ( strcmp( challenge, cls.updateChallenge ) ) {
		return;
	}

	challenge = Info_ValueForKey( info, "motd" );

	Q_strncpyz( cls.updateInfoString, info, sizeof( cls.updateInfoString ) );
	Cvar_Set( "cl_motdString", challenge );
#endif
}

/*
===================
CL_InitServerInfo
===================
*/
void CL_InitServerInfo( serverInfo_t *server, netadr_t *address ) {
	server->adr = *address;
	server->clients = 0;
	server->hostName[0] = '\0';
	server->mapName[0] = '\0';
	server->maxClients = 0;
	server->maxPing = 0;
	server->minPing = 0;
	server->ping = -1;
	server->game[0] = '\0';
	server->gameType = 0;
	server->netType = 0;
	server->punkbuster = 0;
	server->g_humanplayers = -1;
	server->g_needpass = 0;
	server->contentKnown = qfalse;
	server->contentRequired = 0;
	server->contentReady = qfalse;
	server->expectedFingerprint[0] = '\0';
}

/*
===================
CL_GetServerList

A source's servers, its count and the most its list holds; NULL for an
unknown source
===================
*/
serverInfo_t *CL_GetServerList( int source, int **count, int *max ) {
	switch (source) {
		case AS_LOCAL :
			*count = &cls.numlocalservers;
			*max = MAX_OTHER_SERVERS;
			return cls.localServers;
		case AS_MPLAYER:
		case AS_GLOBAL :
			*count = &cls.numglobalservers;
			*max = MAX_GLOBAL_SERVERS;
			return cls.globalServers;
		case AS_FAVORITES :
			*count = &cls.numfavoriteservers;
			*max = MAX_OTHER_SERVERS;
			return cls.favoriteServers;
		case AS_RECENT :
			LAN_LoadRecentServers();
			*count = &cls.numrecentservers;
			*max = MAX_RECENT_SERVERS;
			return cls.recentServers;
	}
	return NULL;
}

#define MAX_SERVERSPERPACKET	256

/*
===================
CL_ServersResponsePacket
===================
*/
void CL_ServersResponsePacket( const netadr_t* from, msg_t *msg, qboolean extended ) {
	int				i, j, count, total;
	netadr_t addresses[MAX_SERVERSPERPACKET];
	int				numservers;
	byte*			buffptr;
	byte*			buffend;
	
	Com_Printf("CL_ServersResponsePacket from %s\n", NET_AdrToStringwPort(*from));

	if (cls.numglobalservers == -1) {
		// state to detect lack of servers or lack of response
		cls.numglobalservers = 0;
		cls.numGlobalServerAddresses = 0;
	}

	// parse through server response string
	numservers = 0;
	buffptr    = msg->data;
	buffend    = buffptr + msg->cursize;

	// advance to initial token
	do
	{
		if(*buffptr == '\\' || (extended && *buffptr == '/'))
			break;
		
		buffptr++;
	} while (buffptr < buffend);

	while (buffptr + 1 < buffend)
	{
		// IPv4 address
		if (*buffptr == '\\')
		{
			buffptr++;

			if (buffend - buffptr < sizeof(addresses[numservers].ip) + sizeof(addresses[numservers].port) + 1)
				break;

			for(i = 0; i < sizeof(addresses[numservers].ip); i++)
				addresses[numservers].ip[i] = *buffptr++;

			addresses[numservers].type = NA_IP;
		}
		// IPv6 address, if it's an extended response
		else if (extended && *buffptr == '/')
		{
			buffptr++;

			if (buffend - buffptr < sizeof(addresses[numservers].ip6) + sizeof(addresses[numservers].port) + 1)
				break;
			
			for(i = 0; i < sizeof(addresses[numservers].ip6); i++)
				addresses[numservers].ip6[i] = *buffptr++;
			
			addresses[numservers].type = NA_IP6;
			addresses[numservers].scope_id = from->scope_id;
		}
		else
			// syntax error!
			break;
			
		// parse out port
		addresses[numservers].port = (*buffptr++) << 8;
		addresses[numservers].port += *buffptr++;
		addresses[numservers].port = BigShort( addresses[numservers].port );

		// syntax check
		if (*buffptr != '\\' && *buffptr != '/')
			break;
	
		numservers++;
		if (numservers >= MAX_SERVERSPERPACKET)
			break;
	}

	count = cls.numglobalservers;

	for (i = 0; i < numservers && count < MAX_GLOBAL_SERVERS; i++) {
		// build net address
		serverInfo_t *server = &cls.globalServers[count];

		// Tequila: It's possible to have sent many master server requests. Then
		// we may receive many times the same addresses from the master server.
		// We just avoid to add a server if it is still in the global servers list.
		for (j = 0; j < count; j++)
		{
			if (NET_CompareAdr(cls.globalServers[j].adr, addresses[i]))
				break;
		}

		if (j < count)
			continue;

		CL_InitServerInfo( server, &addresses[i] );
		// advance to next slot
		count++;
	}

	// if getting the global list
	if ( count >= MAX_GLOBAL_SERVERS && cls.numGlobalServerAddresses < MAX_GLOBAL_SERVERS )
	{
		// if we couldn't store the servers in the main list anymore
		for (; i < numservers && cls.numGlobalServerAddresses < MAX_GLOBAL_SERVERS; i++)
		{
			// just store the addresses in an additional list
			cls.globalServerAddresses[cls.numGlobalServerAddresses++] = addresses[i];
		}
	}

	cls.numglobalservers = count;
	total = count + cls.numGlobalServerAddresses;

	Com_Printf("%d servers parsed (total %d)\n", numservers, total);
}

/*
=================
CL_ChallengeAgain

Back to asking the server for a challenge, with a new client challenge,
when the one the connect carries has run out
=================
*/
static void CL_ChallengeAgain( void ) {
	CL_SessionForget();
	clc.state = CA_CONNECTING;
	clc.challenge = CL_NewChallenge();
	clc.connectTime = -99999;
}

/*
=================
CL_RefusalEnds

Whether a print ends the connect: one from the server it's to, while it's
being made, is a refusal, and ends it unless waiting can change it, as
"Server is full" or a challenge that went astray can, which the connect is
retried for. A password, a ban, a mod's own reason, a server that's
closing can't (LAN-4). A reply to an rcon just sent there isn't a
refusal. The passing ones are the servers' own words: OmniFrag's are in
sv_client.c (SV_RefuseConnect)
=================
*/
static qboolean CL_RefusalEnds( netadr_t from, const char *message ) {
	static const char *const passing[] = {
		"Server is full",				// ioquake3's and its forks'
		"No or bad challenge",			// ioquake3's and CNQ3's
		"Incorrect challenge",			// Quake3e's
		"Reconnecting, please wait",	// Quake3e's, too soon after the last
		"Too many connections",			// Quake3e's, from one address
		"Server is for high pings",		// a ping that can change
		"Server is for low pings",
		"Awaiting CD key authorization",
	};
	size_t	i;

	// a session takes a refusal until the server's first packet: after
	// that, a server drops it over the connection
	if ( ( clc.state != CA_CONNECTING && clc.state != CA_CHALLENGING &&
		!( clc.state == CA_CONNECTED && clc.sessionPending ) ) || !NET_CompareAdr( from, clc.serverAddress ) ) {
		return qfalse;
	}
	if ( NET_CompareAdr( from, cls.rconAddress ) && cls.realtime - cls.rconTime < RCON_REPLY_TIMEOUT ) {
		return qfalse;
	}
	for ( i = 0; i < ARRAY_LEN( passing ); i++ ) {
		if ( !Q_stricmpn( message, passing[i], strlen( passing[i] ) ) ) {
			return qfalse;
		}
	}
	return qtrue;
}

/*
=================
CL_ServerExtensions

The extension bits a server's tokens, the command's arguments from
firstArg on, agree to; 0 when they agree to none. Malformed tokens, or
bits this client never asked for, and the connection is classic
=================
*/
static uint32_t CL_ServerExtensions( int firstArg ) {
	const char	*error;
	uint32_t	bits;

	error = Com_ParseExtensionBitsAndKey( Cmd_ArgsFrom( firstArg ), &bits, NULL );
	if ( !error && ( bits & ~OFX_BUILD ) ) {
		error = "ofx bits this client never asked for";
	}
	if ( error ) {
		Com_DPrintf( "Ignored the server's extension tokens: %s\n", error );
		return 0;
	}
	return bits;
}

/*
=================
CL_ChallengeTag

challengeResponse's ofv, which the connect repeats with what it agreed;
none with the legacy protocol, or from a server that sends none
=================
*/
static void CL_ChallengeTag( void ) {
	extTokens_t	tokens;
	const char	*tag;

	clc.challengeTag[0] = '\0';
#ifdef LEGACY_PROTOCOL
	if ( clc.compat ) {
		return;
	}
#endif
	if ( !Com_ParseExtensionTokens( Cmd_ArgsFrom( 4 ), &tokens ) &&
		( tag = Com_ExtensionValue( &tokens, "ofv" ) ) != NULL ) {
		Q_strncpyz( clc.challengeTag, tag, sizeof( clc.challengeTag ) );
	}
}

/*
=================
CL_ServerFragmentSize

The fragment size challengeResponse's tokens agree to: the one this
client asked for, repeated (off), or 0 for the classic one, never with
the legacy protocol
=================
*/
static int CL_ServerFragmentSize( void ) {
	extTokens_t	tokens;
	int			size;

	if ( clc.serverAddress.type != NA_WEB || Com_ParseExtensionTokens( Cmd_ArgsFrom( 4 ), &tokens ) ) {
		return 0;
	}
#ifdef LEGACY_PROTOCOL
	if ( clc.compat ) {
		return 0;
	}
#endif
	size = Com_ParseFragmentSize( Com_ExtensionValue( &tokens, "off" ) );
	if ( size != NET_WEB_FRAGMENT_SIZE ) {
		if ( size ) {
			Com_DPrintf( "challengeResponse: off %d, not the %d asked for\n", size, NET_WEB_FRAGMENT_SIZE );
		}
		return 0;
	}
	return size;
}

/*
=================
CL_ContentServer

The server connected to, for the content cache, which keeps what each
server sent (P473): the address and port the netchan talks to, never a
name, which can point anywhere later; and with the key the session proved
there, which ties it to this connection. A web connection is none
(Content_ServerOf), what its server sends kept for it alone
=================
*/
static void CL_ContentServer( void ) {
	contentServer_t	server;
	const char		*label = NULL;

	Content_ServerOf( &server, &clc.netchan.remoteAddress, clc.sessionProven ? clc.serverKey : NULL );
	Content_Cache_SetServer( &server );
	if ( clc.netchan.remoteAddress.type != NA_LOOPBACK ) {
		label = cl_webCentral && cl_webCentral->string[0] ? cl_webCentral->string : clc.servername;
		if ( label && !Q_stricmpn( label, "join ", 5 ) ) {
			label += 5;
		}
	}
	Content_Cache_SetServerName( label );
}

/*
=================
CL_EnterVisitedServer

Enters the per-server isolated layer (visited/<id>/) for a remote server:
its proven Ed25519 key fingerprint, or for a classic server without a session
key, a hash of its resolved address and port (or of Com_WebCentral()/servername
for NA_WEB). Local listen servers stay in the player's own home.
=================
*/
static void CL_EnterVisitedServer( void ) {
	char	id[MAX_QPATH];

	if ( clc.netchan.remoteAddress.type == NA_LOOPBACK ) {
		Com_LeaveVisitedServer();
		return;
	}
	if ( clc.sessionProven ) {
		char	fp[IDENT_FINGERPRINT_SIZE];

		Ident_Fingerprint( clc.serverKey, fp );
		Q_strncpyz( id, fp, sizeof( id ) );
	} else {
		const char	*addr = clc.netchan.remoteAddress.type == NA_WEB ?
			( *Com_WebCentral() ? Com_WebCentral() : clc.servername ) :
			NET_AdrToStringwPort( clc.netchan.remoteAddress );
		byte		digest[SHA256_DIGEST_SIZE];
		char		hex[SHA256_HEX_SIZE];

		Com_SHA256Buffer( addr, strlen( addr ), digest );
		Com_SHA256Hex( digest, hex );
		Com_sprintf( id, sizeof( id ), "addr-%.20s", hex );
	}
	Com_EnterVisitedServer( id );
}

/*
=================
CL_CandidateChosen

A candidate connect's server, the address that answered: what goes by the
server's address is redone for it, and reconnect goes there
=================
*/
static void CL_CandidateChosen( netadr_t from ) {
	clc.numCandidates = 0;
	clc.dialed = from;
	clc.fastUntil = clc.giveUpAt = 0;
	CL_ConnectTarget();
	Cvar_Set( "cl_currentServerAddress", NET_AdrToStringwPort( from ) );
	// a web connection's id can't be connected to again: reconnect
	// joins again instead (CL_Reconnect_f)
	if ( from.type != NA_WEB ) {
		Q_strncpyz( cl_reconnectAddress, NET_AdrToStringwPort( from ), sizeof( cl_reconnectAddress ) );
		Q_strncpyz( cl_reconnectExpected, clc.expectedFingerprint, sizeof( cl_reconnectExpected ) );
		cl_reconnectRestricted = qfalse;
	}
}

/*
=================
CL_SessionStart

The session's handshake, once challengeResponse agreed it: this device's
static, a new ephemeral, the prologue (session.h), and message 1, which
the connect carries. qfalse without the randomness for the ephemeral
=================
*/
static qboolean CL_SessionStart( void ) {
	static noiseStatic_t	deviceStatic;
	static qboolean			deviceStaticReady;
	byte					e[NOISE_DHLEN], prologue[SESSION_PROLOGUE_MAX];
	int						prologueLength;

	if ( !Com_DeviceKey() || !Com_RandomSecret( e, sizeof( e ) ) ) {
		return qfalse;
	}
	if ( !deviceStaticReady ) {
		Session_Static( Com_DeviceKey(), &deviceStatic );
		deviceStaticReady = qtrue;
	}
	prologueLength = Session_Prologue( prologue, com_protocol->integer, com_gamename->string, clc.challenge,
		clc.ofx, clc.fragmentSize, Cvar_VariableIntegerValue( "net_qport" ) );
	Noise_Init( &clc.session, qtrue, prologue, prologueLength, &deviceStatic, e );
	Ident_Wipe( e, sizeof( e ) );
	return prologueLength && Noise_WriteMessage( &clc.session, NULL, 0, clc.sessionFirst, NOISE_DHLEN ) == NOISE_DHLEN;
}

// the address the player dialed, which a proxy's hand-off at
// challengeResponse doesn't change (clc.dialed), or the server's
static netadr_t CL_Dialed( void ) {
	return clc.dialed.type != NA_BAD ? clc.dialed : clc.serverAddress;
}

/*
=================
CL_RememberedKey, CL_RememberKey

The key a server is remembered by for this connect: by the name and port
it was dialed by first, when it was dialed by name, then by its address,
so whoever points the name elsewhere doesn't make a first join of it, and
a reconnect by the address finds it too; qfalse for none, and byName says
which held it. Remembered under both, each written only where it differs
=================
*/
static qboolean CL_RememberedKey( const char *name, const char *address, byte key[IDENT_KEY_SIZE], qboolean *byName ) {
	*byName = name[0] && Com_RememberedServerKey( name, key );
	return *byName || ( address[0] && Com_RememberedServerKey( address, key ) );
}

static qboolean CL_RememberKey( const char *name, const char *address, const byte key[IDENT_KEY_SIZE] ) {
	byte		known[IDENT_KEY_SIZE];
	qboolean	ok = qtrue;

	if ( name[0] && !( Com_RememberedServerKey( name, known ) && Ident_Equal32( known, key ) ) ) {
		ok = Com_RememberServerKey( name, key );
	}
	if ( address[0] && !( Com_RememberedServerKey( address, known ) && Ident_Equal32( known, key ) ) ) {
		ok = Com_RememberServerKey( address, key ) && ok;
	}
	return ok;
}

/*
=================
CL_AddressRepeats

Whether an address is one many networks use, a private one (NET_IsPrivate),
so the server there last time may well not be this one: a party's
192.168.1.10 is someone else's at home. A public neighbor on one of this
computer's subnets, or in its IPv6 /64, is one server anywhere
=================
*/
static qboolean CL_AddressRepeats( netadr_t adr ) {
	return NET_IsPrivate( &adr );
}

/*
=================
CL_SessionDowngraded

A connect to an address remembered by a key, that goes on without the
session: it stops, saying why, and /acceptkey forgets the key and
connects plainly (the handshake design, 14.5's downgrade rule). When it's
this device's fault, as it has no key or no randomness, there's nothing to
accept, and the key stays
=================
*/
static void CL_SessionDowngraded( netadr_t named, const char *why, qboolean devicesFault ) {
	const char	*address, *name;
	char		fingerprint[IDENT_FINGERPRINT_SIZE];
	byte		known[IDENT_KEY_SIZE];
	qboolean	byName = qfalse;
	qboolean	pinned = clc.expectedFingerprint[0] && clc.expectedRestricted;

	if ( named.type == NA_WEB || named.type == NA_LOOPBACK ) {
		return;
	}
	address = NET_AdrToStringwPort( named );
	name = NET_CompareAdr( named, clc.dialed ) ? clc.keyName : "";
	if ( !CL_RememberedKey( name, address, known, &byName ) ) {
		if ( !pinned ) {
			return;
		}
		Q_strncpyz( fingerprint, clc.expectedFingerprint, sizeof( fingerprint ) );
	} else {
		if ( byName ) {
			address = name;
		}
		Ident_Fingerprint( known, fingerprint );
	}
	// this device's own fault, not the server's: nothing to accept
	if ( !Com_DeviceKey() || devicesFault ) {
		Com_Error( ERR_DROP, "This device has %s, so it can't join %s, which proved the key %s before, with the "
			"session it needs.", Com_DeviceKey() ? "no randomness for the session" : "no key (" IDENT_DEVICE_FILE ")",
			address, fingerprint );
	}
	// a private address, remembered by address alone, may be another
	// network's server, a stock one too: it's joined plainly, said, and the
	// key kept for the network that has it
	if ( !pinned && !byName && CL_AddressRepeats( named ) ) {
		Com_Printf( "The server at %s, a private address, answered without the session, though one there proved the "
			"key %s before, so it's joined plainly and that key is kept.\n", address, fingerprint );
		return;
	}
	Q_strncpyz( cls.acceptAddress, NET_AdrToStringwPort( named ), sizeof( cls.acceptAddress ) );
	Q_strncpyz( cls.acceptName, name, sizeof( cls.acceptName ) );
	cls.acceptKeyless = qtrue;
	cls.acceptPrompt = qtrue;
	cls.acceptPromptAt = cls.realtime;
	cls.acceptCursorValid = qfalse;
	Com_Error( ERR_DROP, "The server at %s %s, though it proved the key %s before. If its owner didn't move it to a "
		"server that can't, this may be a different server. /acceptkey forgets the key and connects plainly.",
		address, why, fingerprint );
}

/*
=================
CL_SessionKeyAccepted

Whether the key a server proved at message 2 is the one this connect
takes: the one it expects, when it expects one; otherwise this address's
remembered key is compared, and a change said. A candidate connect's
address that proved another key is dropped, and the rest are asked
again; with none left the connect ends
=================
*/
static qboolean CL_SessionKeyAccepted( netadr_t from, const byte key[IDENT_KEY_SIZE] ) {
	char		fingerprint[IDENT_FINGERPRINT_SIZE], before[IDENT_FINGERPRINT_SIZE];
	byte		known[IDENT_KEY_SIZE];
	qboolean	byName;
	netadr_t	named = clc.numCandidates ? from : CL_Dialed();
	int			i;

	Ident_Fingerprint( key, fingerprint );
	// a web connection's id is no address to remember a key by
	clc.keyAddress[0] = '\0';
	if ( clc.expectedFingerprint[0] ) {
		if ( !Q_stricmp( fingerprint, clc.expectedFingerprint ) ) {
			if ( !clc.expectedRestricted ) {
				if ( clc.numCandidates ) {
					CL_CandidateChosen( from );
				}
				// it replaces the address's remembered key once the session is
				// up (CL_SessionUp)
				clc.keyTrust = KEY_EXPECTED;
				if ( from.type != NA_WEB ) {
					Q_strncpyz( clc.keyAddress, NET_AdrToStringwPort( from ), sizeof( clc.keyAddress ) );
				}
				return qtrue;
			}
			// restricted game code's pin narrows trust only: it matched, now
			// fall through to the normal remembered-key rules so game code can
			// never silently replace a remembered key or bypass /acceptkey
		} else {
			qboolean	hadCandidates = clc.numCandidates > 0;

			Com_Printf( "%s answered with key %s, not %s, so it isn't the server asked for.\n",
				NET_AdrToStringwPort( from ), fingerprint, clc.expectedFingerprint );
			for ( i = 0; i < clc.numCandidates; i++ ) {
				if ( NET_CompareAdr( from, clc.candidates[i].adr ) ) {
					clc.candidates[i] = clc.candidates[--clc.numCandidates];
					break;
				}
			}
			if ( !clc.numCandidates ) {
				if ( hadCandidates ) {
					Com_Error( ERR_DROP, "No address answered as the server asked for, so the connect stopped." );
				}
				// A restricted pin (e.g. from the Recent servers tab) offers
				// /acceptkey so rotating a server's key doesn't lock the player
				// out; explicit unrestricted links still hard-fail.
				if ( clc.expectedRestricted && named.type != NA_WEB ) {
					Q_strncpyz( cls.acceptAddress, NET_AdrToStringwPort( named ), sizeof( cls.acceptAddress ) );
					Q_strncpyz( cls.acceptName, NET_CompareAdr( named, clc.dialed ) ? clc.keyName : "",
						sizeof( cls.acceptName ) );
					Com_Memcpy( cls.acceptKey, key, IDENT_KEY_SIZE );
					cls.acceptKeyless = qfalse;
					cls.acceptPrompt = qtrue;
					cls.acceptPromptAt = cls.realtime;
					cls.acceptCursorValid = qfalse;
					Com_Error( ERR_DROP, "The server at %s has a new key (%s, was %s). If its owner didn't reinstall "
						"or replace it, this may be a different server. /acceptkey trusts the new key.",
						cls.acceptName[0] ? cls.acceptName : cls.acceptAddress, fingerprint, clc.expectedFingerprint );
				}
				Com_Error( ERR_DROP, "The server at %s answered with key %s, not %s, so the connect stopped.",
					NET_AdrToStringwPort( from ), fingerprint, clc.expectedFingerprint );
			}
			CL_ChallengeAgain();
			return qfalse;
		}
	}
	// otherwise the key the address is remembered by, the one the player
	// connected to, as a reply from elsewhere is taken too (a proxy's
	// hand-off), must be this one; with none, it's remembered once the
	// session is up
	if ( named.type == NA_WEB ) {
		clc.keyTrust = KEY_FIRST_USE;
		return qtrue;
	}
	Q_strncpyz( clc.keyAddress, NET_AdrToStringwPort( named ), sizeof( clc.keyAddress ) );
	if ( !NET_CompareAdr( named, clc.dialed ) ) {
		clc.keyName[0] = '\0';
	}
	if ( !CL_RememberedKey( clc.keyName, clc.keyAddress, known, &byName ) ) {
		clc.keyTrust = KEY_FIRST_USE;
		return qtrue;
	}
	if ( Ident_Equal32( known, key ) ) {
		clc.keyTrust = KEY_REMEMBERED;
		return qtrue;
	}
	Ident_Fingerprint( known, before );
	// the player may trust it with /acceptkey
	Q_strncpyz( cls.acceptAddress, clc.keyAddress, sizeof( cls.acceptAddress ) );
	Q_strncpyz( cls.acceptName, clc.keyName, sizeof( cls.acceptName ) );
	Com_Memcpy( cls.acceptKey, key, IDENT_KEY_SIZE );
	cls.acceptKeyless = qfalse;
	// a private address, remembered by address alone, may be another
	// network's server: it's joined, sealed with the key that answered, but
	// the connection carries no secret (CL_SecretWithheld), and the address
	// stays remembered by its key until the player trusts the new one
	if ( !byName && CL_AddressRepeats( named ) ) {
		Com_Printf( "The server at %s, a private address, has a different key than last time (%s, was %s). It's "
			"joined, but your server password, login, login_set and claim aren't sent to it, and the address keeps "
			"its key. /acceptkey trusts the new one.\n", clc.keyAddress, fingerprint, before );
		clc.keyTrust = KEY_UNTRUSTED;
		return qtrue;
	}
	// another stops the connect, until the player trusts it
	cls.acceptPrompt = qtrue;
	cls.acceptPromptAt = cls.realtime;
	cls.acceptCursorValid = qfalse;
	Com_Error( ERR_DROP, "The server at %s has a new key (%s, was %s). If its owner didn't reinstall or replace it, "
		"this may be a different server. /acceptkey trusts the new key.", byName ? clc.keyName : clc.keyAddress,
		fingerprint, before );
	return qfalse;
}

/*
=================
CL_SessionAnswer

connectResponse's session part, message 2: read on the handshake, which
a forgery leaves as it was; the server's key checked as its static and as
the one this connect takes; then message 3, with this device's key and
the userinfo, sent at once and again until the server's first packet
(CL_SessionResend), and the transport's keys. qfalse for an answer to
ignore
=================
*/
static qboolean CL_SessionAnswer( netadr_t from, msg_t *msg ) {
	const byte	*blob = msg->data + msg->readcount;
	int			length = msg->cursize - msg->readcount, read, written;
	byte		payload[SESSION_SERVER_MAX], finish[SESSION_CLIENT_MAX], key[IDENT_KEY_SIZE];
	byte		manifest[SHA256_DIGEST_SIZE];
	char		info[MAX_INFO_STRING];
	const char	*line;
	uint64_t	ofk;
	qboolean	hasManifest;
	msg_t		out;
	// a copy, kept only once every check passes, so a message 2 that opens
	// but doesn't hold leaves the handshake for the server's own; in
	// cl_sessionCopy, which CL_SessionForget wipes too, for a check that
	// ends the connect with an error
	noiseHandshake_t	*hs = &cl_sessionCopy;

	*hs = clc.session;
	if ( length < 1 || blob[0] != SESSION_VERSION ) {
		Com_DPrintf( "connectResponse without the session's answer. Ignored.\n" );
		Noise_Wipe( hs );
		return qfalse;
	}
	read = Noise_ReadMessage( hs, blob + 1, length - 1, payload, sizeof( payload ) );
	if ( read < 0 || !Session_ReadServerPayload( payload, read, key, &ofk, manifest, &hasManifest ) ||
		!Session_KeyIsStatic( key, Noise_RemoteStatic( hs ) ) ) {
		Com_DPrintf( "connectResponse whose session doesn't open. Ignored.\n" );
		Noise_Wipe( hs );
		return qfalse;
	}
	if ( !CL_SessionKeyAccepted( from, key ) ) {
		Noise_Wipe( hs );
		return qfalse;
	}
	Com_Memcpy( clc.serverKey, key, IDENT_KEY_SIZE );
	clc.sessionProven = qtrue;
	clc.contentKey = ofk;
	clc.contentManifestKnown = hasManifest;
	if ( hasManifest ) {
		Com_Memcpy( clc.contentManifest, manifest, sizeof( clc.contentManifest ) );
	}

	// message 3, after its line: the userinfo goes here, sealed, but for
	// the server's password when it's a private address's new key, which
	// may be another network's server
	Q_strncpyz( info, Cvar_InfoString( CVAR_USERINFO ), sizeof( info ) );
	if ( clc.keyTrust == KEY_UNTRUSTED ) {
		Info_RemoveKey( info, "password" );
	}
	MSG_InitOOB( &out, clc.sessionFinish, sizeof( clc.sessionFinish ) );
	MSG_WriteLong( &out, -1 );
	line = va( "session %d %d\n", clc.challenge, Cvar_VariableIntegerValue( "net_qport" ) );
	MSG_WriteData( &out, line, (int)strlen( line ) );
	MSG_WriteByte( &out, SESSION_VERSION );
	{
		identKey_t			derivedKey;
		noiseStatic_t		derivedStatic;
		const identKey_t	*clientKey = Com_DeviceKey();

		// On the shared central web page, derive a distinct device key per
		// server from identity.key + serverKey so servers cannot correlate the
		// player across visits. Native clients and host-served pages keep a
		// single device key (docs/design/one-site.md, section 4).
		if ( *Com_WebCentral() ) {
			Ident_DeriveForServer( &derivedKey, clientKey, key );
			Session_Static( &derivedKey, &derivedStatic );
			hs->s = &derivedStatic;
			clientKey = &derivedKey;
		}
		written = Noise_WriteMessage( hs, finish, Session_WriteClientPayload( finish, clientKey->pub, info ),
			out.data + out.cursize, out.maxsize - out.cursize );
		if ( clientKey == &derivedKey ) {
			hs->s = NULL;
			Ident_Wipe( &derivedKey, sizeof( derivedKey ) );
			Ident_Wipe( &derivedStatic, sizeof( derivedStatic ) );
		}
	}
	Ident_Wipe( finish, sizeof( finish ) );
	Ident_Wipe( info, sizeof( info ) );
	if ( written < 0 || !Noise_Split( hs, clc.sendKey, clc.receiveKey ) ) {
		Com_Printf( "The session's last message couldn't be made. Ignored.\n" );
		Noise_Wipe( hs );
		return qfalse;
	}
	clc.sessionFinishLength = out.cursize + written;
	NET_SendPacket( NS_CLIENT, clc.sessionFinishLength, clc.sessionFinish, from );
	clc.sessionFinishSends = 1;
	clc.sessionFinishAt = cls.realtime;
	clc.sessionPending = qtrue;
	// the most current userinfo has been sent, so watch for any newer
	// changes to userinfo variables
	cvar_modifiedFlags &= ~CVAR_USERINFO;
	clc.session = *hs;
	Noise_Wipe( hs );
	return qtrue;
}

/*
=================
CL_SessionResend

Message 3 again, every RETRANSMIT_TIMEOUT until the server's first packet,
three times at most; then the handshake starts over, with a new challenge
and a new ephemeral (the handshake design, 14.3)
=================
*/
static void CL_SessionResend( void ) {
	if ( cls.realtime - clc.sessionFinishAt < RETRANSMIT_TIMEOUT ) {
		return;
	}
	if ( clc.sessionFinishSends >= 3 ) {
		Com_Printf( "The server didn't answer the session's last message, so the connect starts again.\n" );
		CL_ChallengeAgain();
		return;
	}
	NET_SendPacket( NS_CLIENT, clc.sessionFinishLength, clc.sessionFinish, clc.serverAddress );
	clc.sessionFinishSends++;
	clc.sessionFinishAt = cls.realtime;
}

/*
=================
CL_ConnectionlessPacket

Responses to broadcasts, etc
=================
*/
void CL_ConnectionlessPacket( netadr_t from, msg_t *msg ) {
	char	*s;
	char	*c;
	int challenge = 0;

	MSG_BeginReadingOOB( msg );
	MSG_ReadLong( msg );	// skip the -1

	s = MSG_ReadStringLine( msg );

	Cmd_TokenizeString( s );

	c = Cmd_Argv(0);

	Com_DPrintf ("CL packet %s: %s\n", NET_AdrToStringwPort(from), c);

	// challenge from the server we are connecting to
	if (!Q_stricmp(c, "challengeResponse"))
	{
		char *strver;
		uint32_t	ofx = 0;
#ifdef LEGACY_PROTOCOL
		qboolean	compat = clc.compat;
#endif
		int ver;
	
		if (clc.state != CA_CONNECTING)
		{
			Com_DPrintf("Unwanted challenge response received. Ignored.\n");
			return;
		}
		
		c = Cmd_Argv(2);
		if(*c)
			challenge = atoi(c);

		strver = Cmd_Argv(3);
		if(*strver)
		{
			ver = atoi(strver);
			
			if(ver != com_protocol->integer)
			{
#ifdef LEGACY_PROTOCOL
				if(com_legacyprotocol->integer > 0)
				{
					// Server is ioq3 but has a different protocol than we do.
					// Fall back to idq3 protocol.
					clc.compat = qtrue;

					Com_Printf(S_COLOR_YELLOW "Warning: Server reports protocol version %d, "
						   "we have %d. Trying legacy protocol %d.\n",
						   ver, com_protocol->integer, com_legacyprotocol->integer);
				}
				else
#endif
				{
					Com_Printf(S_COLOR_YELLOW "Warning: Server reports protocol version %d, we have %d. "
						   "Trying anyways.\n", ver, com_protocol->integer);
				}
			}
		}
#ifdef LEGACY_PROTOCOL
		else
			clc.compat = qtrue;
		
		if(clc.compat)
		{
			if(!NET_CompareAdr(from, clc.serverAddress))
			{
				// This challenge response is not coming from the expected address.
				// Check whether we have a matching client challenge to prevent
				// connection hi-jacking.
			
				if(!*c || challenge != clc.challenge)
				{
					Com_DPrintf("Challenge response received from unexpected source. Ignored.\n");
					return;
				}
			}
		}
		else
#endif
		{
			if(!*c || challenge != clc.challenge)
			{
				Com_Printf("Bad challenge for challengeResponse. Ignored.\n");
				return;
			}
		}

		// the extensions agreed, after the protocol; never with the legacy one
#ifdef LEGACY_PROTOCOL
		if ( !clc.compat )
#endif
			ofx = CL_ServerExtensions( 4 );

		// every extension rides on the session, which proves the server's
		// key at message 2. A connect expecting a key passes over an answer
		// that can't, before it changes anything, so the expected server's
		// answer still finds the challenge it sent
		if ( !( ofx & OFX_SESSION ) ) {
			ofx = 0;
		}
		// an address remembered by a key, that answers without the
		// session, stops the connect: /acceptkey forgets the key and
		// connects plainly. A connect expecting a key passes over it
		if ( !ofx && ( !clc.expectedFingerprint[0] ||
			( clc.expectedRestricted && !clc.numCandidates &&
				CL_Dialed().type != NA_WEB && CL_Dialed().type != NA_LOOPBACK ) ) ) {
			CL_SessionDowngraded( clc.numCandidates ? from : CL_Dialed(), "answered without the session", qfalse );
		} else if ( !ofx ) {
			if ( !Com_DeviceKey() ) {
				Com_Error( ERR_DROP, "This device has no key (%s), so it can't join a server by its key.",
					IDENT_DEVICE_FILE );
			}
			// a reconnect that wants the join's key says it once, as it may
			// be one that never will (a stock server); a join waits on
			// quietly
			if ( !clc.keyedReconnect ) {
				Com_DPrintf( "%s answered without the session, passed over\n", NET_AdrToStringwPort( from ) );
			} else if ( !clc.unprovenSaid ) {
				Com_Printf( "%s answers without proving a key, so it isn't known to be the server asked for. Waiting "
					"for one that proves %s.\n", NET_AdrToStringwPort( from ), clc.expectedFingerprint );
				clc.unprovenSaid = qtrue;
			}
#ifdef LEGACY_PROTOCOL
			// nor the legacy protocol it took for: the expected server's
			// answer is read as its own
			clc.compat = compat;
#endif
			return;
		}
		clc.ofx = ofx;
		clc.fragmentSize = CL_ServerFragmentSize();
		CL_ChallengeTag();

		// the server is back: what follows is a connect like any other
		if ( cls.reconnect.active ) {
			cls.reconnect.active = qfalse;
			Cvar_Set( "com_errorMessage", "" );
		}

		// start sending challenge response instead of challenge request packets
		clc.challenge = atoi(Cmd_Argv(1));
		clc.state = CA_CHALLENGING;
		clc.connectPacketCount = 0;
		clc.connectTime = -99999;

		// take this address as the new server address.  This allows
		// a server proxy to hand off connections to multiple servers. The
		// key's still looked up by the one dialed (clc.dialed)
		clc.serverAddress = from;
		// the session's handshake, its first message the connect's; without
		// the randomness for it, a classic connect, which a connect
		// expecting a key can't take
		if ( clc.ofx && !CL_SessionStart() ) {
			clc.ofx = 0;
			if ( clc.expectedFingerprint[0] ) {
				Com_Error( ERR_DROP, "This device has no randomness for the session, so it can't join a server by its key." );
			}
			CL_SessionDowngraded( clc.numCandidates ? from : CL_Dialed(), NULL, qtrue );
		}
		// a candidate connect has its server, unless it expects a key: then
		// the others stay until message 2 proves it (CL_SessionKeyAccepted)
		if ( clc.numCandidates && !clc.expectedFingerprint[0] ) {
			CL_CandidateChosen( from );
		}
		Com_DPrintf ("challengeResponse: %d\n", clc.challenge);
		return;
	}

	// server connection
	if ( !Q_stricmp(c, "connectResponse") ) {
		if ( clc.state >= CA_CONNECTED ) {
			Com_Printf ("Dup connect received. Ignored.\n");
			return;
		}
		if ( clc.state != CA_CHALLENGING ) {
			Com_Printf ("connectResponse packet while not connecting. Ignored.\n");
			return;
		}
		if ( !NET_CompareAdr( from, clc.serverAddress ) ) {
			Com_Printf( "connectResponse from wrong address. Ignored.\n" );
			return;
		}

#ifdef LEGACY_PROTOCOL
		if(!clc.compat)
#endif
		{
			c = Cmd_Argv(1);

			if(*c)
				challenge = atoi(c);
			else
			{
				Com_Printf("Bad connectResponse received. Ignored.\n");
				return;
			}
			
			if(challenge != clc.challenge)
			{
				Com_Printf("ConnectResponse with bad challenge received. Ignored.\n");
				return;
			}

			// the session's message 2, which brings the server's key, the
			// content key and the manifest; a classic connection has none
			if ( clc.ofx && !CL_SessionAnswer( from, msg ) ) {
				return;
			}
		}
#ifdef LEGACY_PROTOCOL
		else {
			// nor the fragment size: compat can be set after
			// challengeResponse, and such a server splits at the classic one
			clc.ofx = 0;
			clc.fragmentSize = 0;
		}
#endif
		Com_DPrintf( "connectResponse: extensions %x\n", clc.ofx );

#ifdef LEGACY_PROTOCOL
		Netchan_Setup(NS_CLIENT, &clc.netchan, from, Cvar_VariableValue("net_qport"),
			      clc.challenge, clc.compat);
#else
		Netchan_Setup(NS_CLIENT, &clc.netchan, from, Cvar_VariableValue("net_qport"),
			      clc.challenge, qfalse);
#endif
		// what challengeResponse agreed, as the server's netchan splits
		if ( clc.fragmentSize ) {
			Netchan_SetFragmentSize( &clc.netchan, clc.fragmentSize );
		}
		// the session's keys: every datagram sealed from here on (14.6),
		// the netchan's and OFD's copies alone kept
		if ( clc.sessionProven ) {
			Netchan_SetKeys( &clc.netchan, clc.sendKey, clc.receiveKey );
			OFD_SessionInit( &clc.ofd, clc.sendKey, clc.receiveKey, qfalse );
			Ident_Wipe( clc.sendKey, sizeof( clc.sendKey ) );
			Ident_Wipe( clc.receiveKey, sizeof( clc.receiveKey ) );
		}

		clc.state = CA_CONNECTED;
		clc.lastPacketSentTime = -9999;		// send first packet immediately
		LAN_RecentServer( clc.servername, clc.serverAddress, clc.expectedFingerprint );
		CL_ContentServer();
		CL_EnterVisitedServer();
		return;
	}

	// server responding to an info broadcast
	if ( !Q_stricmp(c, "infoResponse") ) {
		// a server that left saying it's restarting, back
		if ( cls.reconnect.active && !cls.reconnect.trying && clc.state == CA_DISCONNECTED &&
			NET_CompareAdr( from, cls.reconnect.server ) ) {
			CL_ReconnectTry();
			return;
		}
		CL_ServerInfoPacket( from, msg );
		return;
	}

	// server responding to a get playerlist
	if ( !Q_stricmp(c, "statusResponse") ) {
		CL_ServerStatusResponse( from, msg );
		return;
	}

	// echo request from server
	if ( !Q_stricmp(c, "echo") ) {
		// NOTE: we may have to add exceptions for auth and update servers
		if ( NET_CompareAdr( from, clc.serverAddress ) || NET_CompareAdr( from, cls.rconAddress ) ) {
			NET_OutOfBandPrint( NS_CLIENT, from, "%s", Cmd_Argv(1) );
		}
		return;
	}

	// global MOTD from id
	if ( !Q_stricmp(c, "motd") ) {
		CL_MotdPacket( from );
		return;
	}

	// echo request from server
	if ( !Q_stricmp(c, "print") ) {
		// NOTE: we may have to add exceptions for auth and update servers
		if ( NET_CompareAdr( from, clc.serverAddress ) || NET_CompareAdr( from, cls.rconAddress ) ) {
			size_t	length;

			s = MSG_ReadString( msg );

			Q_strncpyz( clc.serverMessage, s, sizeof( clc.serverMessage ) );
			length = strlen( clc.serverMessage );
			while ( length && isspace( (unsigned char)clc.serverMessage[length - 1] ) ) {
				clc.serverMessage[--length] = '\0';
			}

			if ( CL_RefusalEnds( from, clc.serverMessage ) ) {
				CL_Leaving( EXT_LEFT_REFUSED );
				Com_Error( ERR_DROP, "Refused by the server: %s",
					clc.serverMessage[0] ? clc.serverMessage : "no reason given" );
			}
			// a challenge that's run out, as a stateless one does in 16 to
			// 32 seconds while the connect waits for a slot: ask for another
			if ( clc.state == CA_CHALLENGING && NET_CompareAdr( from, clc.serverAddress ) &&
				( !Q_stricmpn( clc.serverMessage, "No or bad challenge", 19 ) ||
				!Q_stricmpn( clc.serverMessage, "Incorrect challenge", 19 ) ) ) {
				CL_ChallengeAgain();
			}
			Com_Printf( "%s", s );
		}
		return;
	}

	// list of servers sent back by a master server (classic)
	if ( !Q_strncmp(c, "getserversResponse", 18) ) {
		CL_ServersResponsePacket( &from, msg, qfalse );
		return;
	}

	// list of servers sent back by a master server (extended)
	if ( !Q_strncmp(c, "getserversExtResponse", 21) ) {
		CL_ServersResponsePacket( &from, msg, qtrue );
		return;
	}

	// one the client doesn't know may be an extension's
	if ( Hooks_ClientConnectionless( &from, NET_PacketProxied() ) ) {
		return;
	}
	Com_DPrintf ("Unknown connectionless packet command.\n");
}


/*
=================
CL_PacketEvent

A packet has arrived from the main event loop
=================
*/
void CL_PacketEvent( netadr_t from, msg_t *msg ) {
	int		headerBytes;

	// what keeps the connection from timing out: on a sealed one only a
	// datagram that opens (below), or a new chunk of the fast download for a
	// transfer this client asked for (CL_ContentData), never any packet
	// at all (the handshake design, 14.6)
	if ( !clc.netchan.sealed ) {
		clc.lastPacketTime = cls.realtime;
	}

	// the fast download's datagrams, which no command parser reads
	if ( OFD_IsContent( msg->data, msg->cursize ) ) {
		CL_ContentPacket( from, msg );
		return;
	}

	if ( msg->cursize >= 4 && *(int *)msg->data == -1 ) {
		CL_ConnectionlessPacket( from, msg );
		return;
	}

	if ( clc.state < CA_CONNECTED ) {
		return;		// can't be a valid sequenced packet
	}

	if ( msg->cursize < 4 ) {
		Com_Printf ("%s: Runt packet\n", NET_AdrToStringwPort( from ));
		return;
	}

	//
	// packet from server
	//
	if ( !NET_CompareAdr( from, clc.netchan.remoteAddress ) ) {
		Com_DPrintf ("%s:sequenced packet without connection\n"
			, NET_AdrToStringwPort( from ) );
		// FIXME: send a client disconnect?
		return;
	}

	if (!CL_Netchan_Process( &clc.netchan, msg) ) {
		return;		// out of order, duplicated, etc
	}
	// the server's first packet: the session's third message got there,
	// and the session is up
	if ( clc.sessionPending ) {
		clc.sessionPending = qfalse;
		CL_SessionUp();
	}

	// the header is different lengths for reliable and unreliable messages
	headerBytes = msg->readcount;

	// track the last message received so it can be returned in 
	// client messages, allowing the server to detect a dropped
	// gamestate
	clc.serverMessageSequence = LittleLong( *(int *)msg->data );

	clc.lastPacketTime = cls.realtime;
	CL_ParseServerMessage( msg );

	//
	// we don't know if it is ok to save a demo message until
	// after we have parsed the frame
	//
	if ( clc.demorecording && !clc.demowaiting ) {
		CL_WriteDemoMessage( msg, headerBytes );
	}
}

/*
==================
CL_CheckTimeout

==================
*/
void CL_CheckTimeout( void ) {
	// a sealed connection that can't seal its next datagram ends: past
	// the guard or the cap (Netchan_Send)
	if ( clc.state >= CA_CONNECTED && clc.netchan.failed ) {
		Com_Error( ERR_DROP, "The connection can't seal more datagrams, so it ended. Connect again." );
	}

	//
	// check timeout
	//
	if ( ( !CL_CheckPaused() || !sv_paused->integer ) 
		&& clc.state >= CA_CONNECTED && clc.state != CA_CINEMATIC
	    && cls.realtime - clc.lastPacketTime > cl_timeout->value*1000) {
		if (++cl.timeoutcount > 5) {	// timeoutcount saves debugger
			Com_Printf ("\nServer connection timed out.\n");
			CL_Disconnect( qtrue );
			// the connection lost, not the player's own disconnect
			CL_Left( EXT_LEFT_LOST, "Server connection timed out." );
			return;
		}
	} else {
		cl.timeoutcount = 0;
	}
}

/*
==================
CL_CheckConnection

A connection its transport knows failed or closed, as a web client's
does, ends the connect, or the game, at once and says why, rather than at
a timeout; one lost in the game is joined again by itself
(CL_ReconnectLost)
==================
*/
// whether a server command the game hasn't run yet is the server's
// disconnect: its reason, a kick's say, comes before the transport's
static qboolean CL_DisconnectQueued( void ) {
	int		i;

	for ( i = clc.lastExecutedServerCommand + 1; i <= clc.serverCommandSequence; i++ ) {
		if ( !Q_strncmp( clc.serverCommands[i & ( MAX_RELIABLE_COMMANDS - 1 )], "disconnect", 10 ) ) {
			return qtrue;
		}
	}
	return qfalse;
}

static void CL_CheckConnection( void ) {
	static int	deferredAt;		// when a failure first waited for a queued disconnect, 0 for none
	const char	*failure;
	netLoss_t	loss;

	if ( clc.state < CA_CONNECTING || clc.state == CA_CINEMATIC ) {
		deferredAt = 0;
		return;
	}
	failure = NET_ConnectionFailure( clc.serverAddress, &loss );
	// the game runs the server's disconnect this frame, and its reason
	// decides: a kicked player isn't joined again (CL_ReconnectDropped).
	// For a second at most, should the game not run it
	if ( failure && clc.state == CA_ACTIVE && CL_DisconnectQueued( ) ) {
		if ( !deferredAt ) {
			deferredAt = cls.realtime;
		}
		if ( cls.realtime - deferredAt < 1000 ) {
			return;
		}
	}
	deferredAt = 0;
	if ( failure ) {
		// joining again by itself, the menu saying so in place of the
		// error, or not again, the error saying why
		Com_Error( ERR_DROP, "%s", CL_ReconnectLost( failure, loss ) );
	}
}

/*
==================
CL_CheckPaused
Check whether client has been paused.
==================
*/
qboolean CL_CheckPaused(void)
{
	// if cl_paused->modified is set, the cvar has only been changed in
	// this frame. Keep paused in this frame to ensure the server doesn't
	// lag behind.
	if(cl_paused->integer || cl_paused->modified)
		return qtrue;
	
	return qfalse;
}

//============================================================================

/*
==================
CL_CheckUserinfo

==================
*/
void CL_CheckUserinfo( void ) {
	// don't add reliable commands when not yet connected
	if(clc.state < CA_CONNECTED)
		return;

	// don't overflow the reliable command buffer when paused
	if(CL_CheckPaused())
		return;

	// send a reliable userinfo update if needed
	if(cvar_modifiedFlags & CVAR_USERINFO)
	{
		cvar_modifiedFlags &= ~CVAR_USERINFO;
		CL_AddReliableCommand(va("userinfo \"%s\"", Cvar_InfoString( CVAR_USERINFO ) ), qfalse);
	}
}

/*
==================
CL_ReportState

Tells the engine extensions (hooks.h) what changed since the last frame:
whether a demo plays, then the connection's state, then a leave of a
server that nothing followed, neither a wait to go back nor a connect
elsewhere; and a web page the same leave (Module.left)
==================
*/
static void CL_ReportState( void ) {
	static connstate_t	reportedState = CA_UNINITIALIZED;
	static qboolean		reportedDemo = qfalse;

	if ( clc.demoplaying != reportedDemo ) {
		reportedDemo = clc.demoplaying;
		Hooks_DemoPlayback( reportedDemo );
	}
	if ( clc.state != reportedState ) {
		reportedState = clc.state;
		Hooks_ClientStateChanged( reportedState );
	}
	if ( cl_left.pending ) {
		cl_left.pending = qfalse;
		// at the menu, or under a cinematic, as the logo plays as a page
		// opens: no server either way
		if ( ( clc.state == CA_DISCONNECTED || clc.state == CA_CINEMATIC ) && !cls.reconnect.active && !clc.demoplaying ) {
			Hooks_ClientLeft( cl_left.kind, cl_left.reason );
#ifdef __EMSCRIPTEN__
			MAIN_THREAD_EM_ASM( { Module.left?.( UTF8ToString( $0 ), UTF8ToString( $1 ) ); }, extLeftNames[cl_left.kind],
				cl_left.reason );
#endif
		}
	}
	// a kind said in a frame whose leave didn't come is no later leave's
	cl_leaving = -1;
}

connstate_t CL_ExtState( void ) {
	return clc.state;
}

const char *CL_ExtDemoName( void ) {
	return clc.demoplaying ? clc.demoName : "";
}

const char *CL_ExtServerAddress( void ) {
	if ( clc.state < CA_CONNECTING || clc.state == CA_CINEMATIC || clc.demoplaying ) {
		return "";
	}
	if ( NET_IsLocalAddress( clc.serverAddress ) ) {
		return "localhost";
	}
	return NET_AdrToStringwPort( clc.serverAddress );
}

// the gamestate's, which CL_ClearState empties as the client disconnects
const char *CL_ExtServerInfo( void ) {
	const char	*info;

	if ( clc.state < CA_LOADING || clc.state == CA_CINEMATIC ) {
		return "";
	}
	info = CL_ExtConfigString( CS_SERVERINFO );
	return strlen( info ) < BIG_INFO_STRING ? info : "";
}

int CL_ExtClientNum( void ) {
	return clc.state >= CA_LOADING && clc.state != CA_CINEMATIC ? clc.clientNum : -1;
}

qboolean CL_ExtPlayerState( playerState_t *ps ) {
	if ( clc.state != CA_ACTIVE || !cl.snap.valid ) {
		return qfalse;
	}
	*ps = cl.snap.ps;
	return qtrue;
}

/*
==================
CL_Frame

==================
*/
void CL_Frame ( int msec ) {

	if ( !com_cl_running->integer ) {
		return;
	}

	CL_ReportState();

	// the touch log runs on the menus too, and while paused or disconnected
	CL_TouchLogFrame( );

#ifdef __EMSCRIPTEN__
	{
		// the page asks a player in a match before closing it, and not one
		// on the menu or watching a demo
		static qboolean wasPlaying = qfalse;
		qboolean playing = clc.state == CA_ACTIVE && !clc.demoplaying;

		if ( playing != wasPlaying ) {
			MAIN_THREAD_EM_ASM( { Module.setPlaying?.( $0 ); }, playing );
			wasPlaying = playing;
		}
	}
#endif

	// the content cache's paks go once the server that wanted them has
	if ( clc.state == CA_DISCONNECTED ) {
		FS_UnmountCachePaks();
	}

	// the fast download's decisions (SV_Frame polls the pak index's hashing)
	CL_ContentFrame();

	// the demo browser's demos, read a slice a frame
	CL_DemoInfoFrame();

	// for the menus, which show the cap com_maxfps -1 and -2 hold there
	if ( cl_movesByFrame->integer != CL_MovesByFrame() ) {
		Cvar_SetValue( "cl_movesByFrame", CL_MovesByFrame() );
	}

#ifdef USE_HTTP
	if(clc.httpUsed) {
		char error[MAX_STRING_CHARS];

		if(clc.downloadHTTP) {
			if(!CL_HTTP_PerformDownload(error, sizeof(error), &clc.downloadHTTPStatus))
				CL_CheckDownloadSize();
			else if(*error)
				CL_DownloadFailed(error);
			else
				CL_NextDownload();
		}

		// we can't process frames normally when in disconnected
		// download mode since the ui vm expects clc.state to be
		// CA_CONNECTED
		if(clc.disconnectedForHttpDownload) {
			cls.realFrametime = msec;
			cls.frametime = msec;
			cls.realtime += cls.frametime;
			SCR_UpdateScreen();
			S_Update();
			Con_RunConsole();
			cls.framecount++;
			return;
		}
	}
#endif

	if ( demoErrorPending ) {
		CL_ContinueDemos( );
	}

	// before the menu comes up, which reads its message
	CL_ReconnectFrame( );

	if ( cls.cddialog ) {
		// bring up the cd error dialog if needed
		cls.cddialog = qfalse;
		VM_Call( uivm, UI_SET_ACTIVE_MENU, UIMENU_NEED_CD );
	} else	if ( clc.state == CA_DISCONNECTED && !( Key_GetCatcher( ) & KEYCATCH_UI )
		&& !com_sv_running->integer && uivm ) {
		// if disconnected, bring up the menu
		S_StopAllSounds();
		VM_Call( uivm, UI_SET_ACTIVE_MENU, UIMENU_MAIN );
	}

	// if recording an avi, lock to a fixed fps
	if ( CL_VideoRecording( ) && cl_aviFrameRate->integer && msec) {
		// save the current screen
		if ( clc.state == CA_ACTIVE || cl_forceavidemo->integer) {
			float fps = MIN(cl_aviFrameRate->value * com_timescale->value, 1000.0f);
			float frameDuration = MAX(1000.0f / fps, 1.0f) + clc.aviVideoFrameRemainder;

			CL_TakeVideoFrame( );

			msec = (int)frameDuration;
			clc.aviVideoFrameRemainder = frameDuration - msec;
		}
	}
	
	if( cl_autoRecordDemo->integer ) {
		if( clc.state == CA_ACTIVE && !clc.demorecording && !clc.demoplaying ) {
			// If not recording a demo, and we should be, start one
			qtime_t	now;
			char		*nowString;
			char		*p;
			char		mapName[ MAX_QPATH ];
			char		serverName[ MAX_OSPATH ];

			Com_RealTime( &now );
			nowString = va( "%04d%02d%02d%02d%02d%02d",
					1900 + now.tm_year,
					1 + now.tm_mon,
					now.tm_mday,
					now.tm_hour,
					now.tm_min,
					now.tm_sec );

			Q_strncpyz( serverName, clc.servername, MAX_OSPATH );
			// Replace the ":" in the address as it is not a valid
			// file name character
			p = strstr( serverName, ":" );
			if( p ) {
				*p = '.';
			}

			Q_strncpyz( mapName, COM_SkipPath( cl.mapname ), sizeof( cl.mapname ) );
			COM_StripExtension(mapName, mapName, sizeof(mapName));

			Cbuf_ExecuteText( EXEC_NOW,
					va( "record %s-%s-%s", nowString, serverName, mapName ) );
		}
		else if( clc.state != CA_ACTIVE && clc.demorecording ) {
			// Recording, but not CA_ACTIVE, so stop recording
			CL_StopRecord_f( );
		}
	}

	// save the msec before checking pause
	cls.realFrametime = msec;

	// decide the simulation time
	cls.frametime = msec;

	cls.realtime += cls.frametime;

	if ( cl_timegraph->integer ) {
		SCR_DebugGraph ( cls.realFrametime * 0.25 );
	}

	// see if we need to update any userinfo
	CL_CheckUserinfo();

	// if we haven't gotten a packet in a long time,
	// drop the connection
	CL_CheckTimeout();
	CL_CheckConnection();

	// send intentions now
	CL_SendCmd();

	// resend a connection request if necessary
	CL_CheckForResend();
	CL_CheckDoneDownload();

	// decide on the serverTime to render
	CL_SetCGameTime();

	// update the screen
	SCR_UpdateScreen();

	// update audio
	S_Update();

#ifdef USE_VOIP
	CL_CaptureVoip();
#endif

#ifdef USE_MUMBLE
	CL_UpdateMumble();
#endif

	// advance local effects for next frame
	SCR_RunCinematic();

	Con_RunConsole();

	cls.framecount++;
}


//============================================================================

/*
================
CL_RefPrintf

DLL glue
================
*/
static Q_PRINTF_FUNC(2, 3) void QDECL CL_RefPrintf( int print_level, const char *fmt, ...) {
	va_list		argptr;
	char		msg[MAXPRINTMSG];
	
	va_start (argptr,fmt);
	Q_vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);

	if ( print_level == PRINT_ALL ) {
		Com_Printf ("%s", msg);
	} else if ( print_level == PRINT_WARNING ) {
		Com_Printf (S_COLOR_YELLOW "%s", msg);		// yellow
	} else if ( print_level == PRINT_ERROR ) {
		Com_Printf (S_COLOR_RED "%s", msg);			// red
	} else if ( print_level == PRINT_DEVELOPER ) {
		Com_DPrintf (S_COLOR_RED "%s", msg);		// red - developer only
	}
}



/*
============
CL_ShutdownRef
============
*/
void CL_ShutdownRef( void ) {
	if ( re.Shutdown ) {
		re.Shutdown( qtrue );
	}

	Com_Memset( &re, 0, sizeof( re ) );

#ifdef USE_RENDERER_DLOPEN
	if ( rendererLib ) {
		Sys_UnloadLibrary( rendererLib );
		rendererLib = NULL;
	}
#endif
}

/*
============
CL_ResizeWindow

Follows a change in the window's size without a vid_restart, if the
renderer can and the running game modules read glconfig every frame
============
*/
qboolean CL_ResizeWindow( void ) {
	// a renderer starting takes the window's size then: a vid_restart now,
	// as a map or demo loads, would only interrupt it
	if ( !cls.rendererStarted ) {
		return qtrue;
	}
	if ( ( cls.uiStarted && !cls.uiResizesInPlace ) || ( cls.cgameStarted && !cls.cgameResizesInPlace ) ) {
		return qfalse;
	}
	if ( !re.ResizeWindow || !re.ResizeWindow( &cls.glconfig ) ) {
		return qfalse;
	}

	// the video was sized from the old window
	if ( CL_VideoRecording( ) ) {
		CL_CloseAVI( );
	}

	return qtrue;
}

/*
============
CL_GetSafeArea

The window's safe area in pixels, as x, y, width and height, for the game
modules' trap_GetSafeArea: the whole window where the system reports none
============
*/
void CL_GetSafeArea( int rect[4] ) {
	if ( !IN_GetSafeArea( rect ) ) {
		rect[0] = rect[1] = 0;
		rect[2] = cls.glconfig.vidWidth;
		rect[3] = cls.glconfig.vidHeight;
	}
}

/*
============
CL_FrameReady

Whether the renderer is ready for a new frame, or is still drawing the
last, where it can't wait for that itself (the web)
============
*/
qboolean CL_FrameReady( void ) {
	if ( !cls.rendererStarted || !re.FrameReady ) {
		return qtrue;
	}

	return re.FrameReady( );
}

/*
============
CL_MovesByFrame

Whether the server moves the player in steps of the frame's length rather
than in fixed steps, where the frame rate sets jumps (Com_MovesByFrame).
Menus and demos don't
============
*/
qboolean CL_MovesByFrame( void ) {
	return clc.state == CA_ACTIVE && !clc.demoplaying && cl.movesByFrame;
}

/*
============
CL_InitRenderer
============
*/
void CL_InitRenderer( void ) {
	// this sets up the renderer and calls R_Init
	re.BeginRegistration( &cls.glconfig );

	// load character sets
	cls.charSetShader = re.RegisterShader( "gfx/2d/bigchars" );
	cls.whiteShader = re.RegisterShader( "white" );
	cls.consoleShader = re.RegisterShader( "console" );

	Hooks_RendererStarted();
}

/*
============================
CL_StartHunkUsers

After the server has cleared the hunk, these will need to be restarted
This is the only place that any of these functions are called from
============================
*/
void CL_StartHunkUsers( qboolean rendererOnly ) {
	if (!com_cl_running) {
		return;
	}

	if ( !com_cl_running->integer ) {
		return;
	}

	if ( !cls.rendererStarted ) {
		cls.rendererStarted = qtrue;
		CL_InitRenderer();
	}

	if ( rendererOnly ) {
		return;
	}

	if ( !cls.soundStarted ) {
		cls.soundStarted = qtrue;
		S_Init();
	}

	if ( !cls.soundRegistered ) {
		cls.soundRegistered = qtrue;
		S_BeginRegistration();
	}

	if( com_dedicated->integer ) {
		return;
	}

	if ( !cls.uiStarted ) {
		cls.uiStarted = qtrue;
		CL_InitUI();
	}
}

/*
============
CL_RefMalloc
============
*/
void *CL_RefMalloc( int size ) {
	return Z_TagMalloc( size, TAG_RENDERER );
}

int CL_ScaledMilliseconds(void) {
	return Sys_Milliseconds()*com_timescale->value;
}

/*
============
CL_FrameDrawn

The renderer says the frame's drawing has ended, before its swap
(ri.FrameDrawn): frames started just before the display's blank are timed
to it (Com_ClientFrameEnded), as the swap can wait for the blank
============
*/
static void CL_FrameDrawn( void ) {
	com_frameDrawnTime = Sys_Nanoseconds();
}

/*
============
CL_InitRef
============
*/
#ifdef USE_RENDERER_DLOPEN
/*
============
CL_ValidRendererName

Letters, digits and underscores only
============
*/
static qboolean CL_ValidRendererName( const char *s ) {
	if ( !*s ) {
		return qfalse;
	}
	for ( ; *s; s++ ) {
		if ( !( *s >= 'a' && *s <= 'z' ) && !( *s >= 'A' && *s <= 'Z' ) &&
			!( *s >= '0' && *s <= '9' ) && *s != '_' ) {
			return qfalse;
		}
	}
	return qtrue;
}
#endif

void CL_InitRef( void ) {
	refimport_t	ri;
	refexport_t	*ret;
#ifdef USE_RENDERER_DLOPEN
	GetRefAPI_t		GetRefAPI;
	char			dllName[MAX_OSPATH];
#endif

	Com_Printf( "----- Initializing Renderer ----\n" );

	// after a crash, this run starts in a small window, not centered; the
	// player's own settings aren't touched, and come back at the next start
	if ( Cvar_VariableIntegerValue( "com_abnormalExit" ) ) {
		Cvar_SetFrom( "r_mode", va( "%d", R_MODE_FALLBACK ), CVAR_SOURCE_SESSION, qtrue );
		Cvar_SetFrom( "r_fullscreen", "0", CVAR_SOURCE_SESSION, qtrue );
		Cvar_SetFrom( "r_centerWindow", "0", CVAR_SOURCE_SESSION, qtrue );
		Cvar_Set( "com_abnormalExit", "0" );
	}

#ifdef USE_RENDERER_DLOPEN
	cl_renderer = Cvar_Get("cl_renderer", "opengl2", CVAR_ARCHIVE | CVAR_LATCH);

	// the name becomes part of a library's file name, which must stay in
	// the engine's directory
	if ( !CL_ValidRendererName( cl_renderer->string ) ) {
		Com_Printf( "cl_renderer \"%s\" isn't a renderer's name, using %s\n",
			cl_renderer->string, cl_renderer->resetString );
		Cvar_ForceReset( "cl_renderer" );
	}

	Com_sprintf(dllName, sizeof(dllName), "renderer_%s" DLL_EXT, cl_renderer->string);

	if(!(rendererLib = Sys_LoadDll(dllName, qfalse)) && strcmp(cl_renderer->string, cl_renderer->resetString))
	{
		Com_Printf("failed:\n\"%s\"\n", Sys_LibraryError());
		Cvar_ForceReset("cl_renderer");

		Com_sprintf(dllName, sizeof(dllName), "renderer_%s" DLL_EXT, cl_renderer->resetString);
		rendererLib = Sys_LoadDll(dllName, qfalse);
	}

	if(!rendererLib)
	{
		Com_Printf("failed:\n\"%s\"\n", Sys_LibraryError());
		Com_Error(ERR_FATAL, "Failed to load renderer");
	}

	GetRefAPI = (GetRefAPI_t)Sys_LoadFunction(rendererLib, "GetRefAPI");
	if(!GetRefAPI)
	{
		Com_Error(ERR_FATAL, "Can't load symbol GetRefAPI: '%s'",  Sys_LibraryError());
	}
#endif

	ri.Cmd_AddCommand = Cmd_AddCommand;
	ri.Cmd_RemoveCommand = Cmd_RemoveCommand;
	ri.Cmd_Argc = Cmd_Argc;
	ri.Cmd_Argv = Cmd_Argv;
	ri.Cmd_ExecuteText = Cbuf_ExecuteText;
	ri.Printf = CL_RefPrintf;
	ri.Error = Com_Error;
	ri.Milliseconds = CL_ScaledMilliseconds;
	ri.Malloc = CL_RefMalloc;
	ri.Free = Z_Free;
#ifdef HUNK_DEBUG
	ri.Hunk_AllocDebug = Hunk_AllocDebug;
#else
	ri.Hunk_Alloc = Hunk_Alloc;
#endif
	ri.Hunk_AllocateTempMemory = Hunk_AllocateTempMemory;
	ri.Hunk_FreeTempMemory = Hunk_FreeTempMemory;

	ri.CM_ClusterPVS = CM_ClusterPVS;
	ri.CM_DrawDebugSurface = CM_DrawDebugSurface;

	ri.FS_ReadFile = FS_ReadFile;
	ri.FS_FreeFile = FS_FreeFile;
	ri.FS_WriteFile = FS_WriteFile;
	ri.FS_FreeFileList = FS_FreeFileList;
	ri.FS_ListFiles = FS_ListFiles;
	ri.FS_FileIsInPAK = FS_FileIsInPAK;
	ri.FS_FileExists = FS_FileExists_HomeData;
	ri.FS_FileTier = FS_FileTier;
	ri.FS_FileSource = FS_FileSource;
	ri.FS_LastFileSource = FS_LastFileSource;
	ri.Cvar_Get = Cvar_Get;
	ri.Cvar_Set = Cvar_Set;
	ri.Cvar_SetValue = Cvar_SetValue;
	ri.Cvar_CheckRange = Cvar_CheckRange;
	ri.Cvar_SetDescription = Cvar_SetDescription;
	ri.Cvar_VariableIntegerValue = Cvar_VariableIntegerValue;

	// cinematic stuff

	ri.CIN_UploadCinematic = CIN_UploadCinematic;
	ri.CIN_PlayCinematic = CIN_PlayCinematic;
	ri.CIN_RunCinematic = CIN_RunCinematic;
  
	ri.CL_WriteAVIVideoFrame = CL_WriteAVIVideoFrame;

	ri.IN_Init = IN_Init;
	ri.IN_Shutdown = IN_Shutdown;
	ri.IN_Restart = IN_Restart;
	ri.CreateFullscreen = Present_CreateFullscreen;

	ri.ftol = Q_ftol;

	ri.Sys_SetEnv = Sys_SetEnv;
	ri.Sys_GLimpSafeInit = Sys_GLimpSafeInit;
	ri.Sys_GLimpInit = Sys_GLimpInit;
	ri.Sys_LowPhysicalMemory = Sys_LowPhysicalMemory;
	ri.Nanoseconds = Sys_Nanoseconds;
	ri.FrameDrawn = CL_FrameDrawn;

	ret = GetRefAPI( REF_API_VERSION, &ri );

#if defined __USEA3D && defined __A3D_GEOM
	hA3Dg_ExportRenderGeom (ret);
#endif

	Com_Printf( "-------------------------------\n");

	if ( !ret ) {
		Com_Error (ERR_FATAL, "Couldn't initialize refresh" );
	}

	re = *ret;
	CL_UISpeedsRendererLoaded();

	// unpause so the cgame definitely gets a snapshot and renders a frame
	Cvar_Set( "cl_paused", "0" );
}


//===========================================================================================


void CL_SetModel_f( void ) {
	char	*arg;
	char	name[256];

	arg = Cmd_Argv( 1 );
	if (arg[0]) {
		Cvar_Set( "model", arg );
		Cvar_Set( "headmodel", arg );
	} else {
		Cvar_VariableStringBuffer( "model", name, sizeof(name) );
		Com_Printf("model is set to %s\n", name);
	}
}


//===========================================================================================


/*
===============
CL_Video_f

video
video [filename]
===============
*/
void CL_Video_f( void )
{
  char  filename[ MAX_OSPATH ];
  int   i, last;

  if( !clc.demoplaying )
  {
    Com_Printf( "The video command can only be used when playing back demos\n" );
    return;
  }

  if( Cmd_Argc( ) == 2 )
  {
    // explicit filename
    Com_sprintf( filename, MAX_OSPATH, "videos/%s.avi", Cmd_Argv( 1 ) );
  }
  else
  {
    // scan for a free filename
    for( i = 0; i <= 9999; i++ )
    {
      int a, b, c, d;

      last = i;

      a = last / 1000;
      last -= a * 1000;
      b = last / 100;
      last -= b * 100;
      c = last / 10;
      last -= c * 10;
      d = last;

      Com_sprintf( filename, MAX_OSPATH, "videos/video%d%d%d%d.avi",
          a, b, c, d );

      if( !FS_FileExists_HomeData( filename ) )
        break; // file doesn't exist
    }

    if( i > 9999 )
    {
      Com_Printf( S_COLOR_RED "ERROR: no free file names to create video\n" );
      return;
    }
  }

  CL_OpenAVIForWriting( filename );
}

/*
===============
CL_StopVideo_f
===============
*/
void CL_StopVideo_f( void )
{
  CL_CloseAVI( );
}

/*
===============
CL_GenerateQKey

test to see if a valid QKEY_FILE exists.  If one does not, try to generate
it by filling it with 2048 bytes of random data.
===============
*/
static void CL_GenerateQKey(void)
{
	int len = 0;
	unsigned char buff[ QKEY_SIZE ];
	fileHandle_t f;

	len = FS_BaseDir_FOpenFileRead( QKEY_FILE, &f );
	FS_FCloseFile( f );
	if( len == QKEY_SIZE ) {
		Com_Printf( "QKEY found.\n" );
		return;
	}
	else {
		if( len > 0 ) {
			Com_Printf( "QKEY file size != %d, regenerating\n",
				QKEY_SIZE );
		}

		Com_Printf( "QKEY building random string\n" );
		Com_RandomBytes( buff, sizeof(buff) );

		f = FS_BaseDir_FOpenFileWrite_HomeState( QKEY_FILE );
		if( !f ) {
			Com_Printf( "QKEY could not open %s for write\n",
				QKEY_FILE );
			return;
		}
		FS_Write( buff, sizeof(buff), f );
		FS_FCloseFile( f );
		Com_Printf( "QKEY generated\n" );
	}
} 

void CL_Sayto_f( void ) {
	char		*rawname;
	char		name[MAX_NAME_LENGTH];
	char		cleanName[MAX_NAME_LENGTH];
	const char	*info;
	int			count;
	int			i;
	int			clientNum;
	char		*p;

	if ( Cmd_Argc() < 3 ) {
		Com_Printf ("sayto <player name> <text>\n");
		return;
	}

	rawname = Cmd_Argv(1);

	Com_FieldStringToPlayerName( name, MAX_NAME_LENGTH, rawname );

	info = CL_ExtConfigString( CS_SERVERINFO );
	count = atoi( Info_ValueForKey( info, "sv_maxclients" ) );

	clientNum = -1;
	for( i = 0; i < count; i++ ) {

		info = cl.gameState.stringData + cl.gameState.stringOffsets[CS_PLAYERS+i];
		Q_strncpyz( cleanName, Info_ValueForKey( info, "n" ), sizeof(cleanName) );
		Q_CleanStr( cleanName );

		if ( !Q_stricmp( cleanName, name ) ) {
			clientNum = i;
			break;
		}
	}
	if( clientNum <= -1 )
	{
		Com_Printf ("No such player name: %s.\n", name);
		return;
	}

	p = Cmd_ArgsFrom(2);

	if ( *p == '"' ) {
		p++;
		p[strlen(p)-1] = 0;
	}

	CL_AddReliableCommand(va("tell %i \"%s\"", clientNum, p ), qfalse);
}

/*
==================
CL_RecentServersClear_f

Forgets the servers this client joined (cl_recentServers)
==================
*/
static void CL_RecentServersClear_f( void ) {
	// the player's, as the setting is private, not game code's
	if ( Cmd_IsRestricted() ) {
		Com_Printf( "recentservers_clear: not from game code\n" );
		return;
	}
	Cvar_Set( "cl_recentServers", "" );
}

/*
====================
CL_Init
====================
*/
void CL_Init( void ) {
	Com_Printf( "----- Client Initialization -----\n" );

	Con_Init ();

	if(!com_fullyInitialized)
	{
		CL_ClearState();
		clc.state = CA_DISCONNECTED;	// no longer CA_UNINITIALIZED
		cl_oldGameSet = qfalse;
	}

	cls.realtime = 0;

	CL_InitInput ();
	Present_Init ();
	CL_UISpeedsInit ();

	//
	// register our variables
	//
	cl_noprint = Cvar_Get( "cl_noprint", "0", 0 );
#ifdef UPDATE_SERVER_NAME
	cl_motd = Cvar_Get ("cl_motd", "0", 0);
	Cvar_SetDescription( cl_motd,
		"Whether to ask id's update server for its message of the day at each connect\n"
		"With 1, every connect sends the graphics driver's name and the game's version to "
		UPDATE_SERVER_NAME ", id's server from the original release, for a message the old menus scroll. "
		"0, the default, asks nothing." );
#endif

	cl_timeout = Cvar_Get ("cl_timeout", "200", 0);

	cl_timeNudge = Cvar_Get ("cl_timeNudge", "0", CVAR_TEMP );
	cl_shownet = Cvar_Get ("cl_shownet", "0", CVAR_TEMP );
	cl_showSend = Cvar_Get ("cl_showSend", "0", CVAR_TEMP );
	cl_showTimeDelta = Cvar_Get ("cl_showTimeDelta", "0", CVAR_TEMP );
	cl_freezeDemo = Cvar_Get ("cl_freezeDemo", "0", CVAR_TEMP );
	rcon_client_password = Cvar_Get ("rconPassword", "", CVAR_TEMP | CVAR_PRIVATE );
	cl_activeAction = Cvar_Get( "activeAction", "", CVAR_TEMP );

	cl_timedemo = Cvar_Get ("timedemo", "0", 0);
	cl_timedemoLog = Cvar_Get ("cl_timedemoLog", "", CVAR_ARCHIVE);
	cl_autoRecordDemo = Cvar_Get ("cl_autoRecordDemo", "0", CVAR_ARCHIVE);
	// set on its command line by a web page that plays whichever server its
	// address names, as the name it reached the server at; nothing else may
	// set it (CL_SystemInfoChanged)
	cl_webCentral = Cvar_GetStart( "cl_webCentral", "", CVAR_PROTECTED );
	Cvar_SetDescription( cl_webCentral, "The name a web page that plays whichever server its address names reached the server at, "
		"set by that page alone; such a page plays the base game only. Empty on any other page and natively." );
	cl_aviFrameRate = Cvar_Get ("cl_aviFrameRate", "25", CVAR_ARCHIVE);
	cl_aviMotionJpeg = Cvar_Get ("cl_aviMotionJpeg", "1", CVAR_ARCHIVE);
	cl_forceavidemo = Cvar_Get ("cl_forceavidemo", "0", 0);

	rconAddress = Cvar_Get ("rconAddress", "", CVAR_PRIVATE);

	cl_yawspeed = Cvar_Get ("cl_yawspeed", "140", CVAR_ARCHIVE);
	cl_pitchspeed = Cvar_Get ("cl_pitchspeed", "140", CVAR_ARCHIVE);
	cl_anglespeedkey = Cvar_Get ("cl_anglespeedkey", "1.5", CVAR_ARCHIVE);

	cl_maxpackets = Cvar_Get ("cl_maxpackets", "125", CVAR_ARCHIVE_ND );
	cl_packetdup = Cvar_Get ("cl_packetdup", "1", CVAR_ARCHIVE );

	cl_run = Cvar_Get ("cl_run", "1", CVAR_ARCHIVE);
	cl_sensitivity = Cvar_Get ("sensitivity", "5", CVAR_ARCHIVE);
	cl_mouseAccel = Cvar_Get ("cl_mouseAccel", "0", CVAR_ARCHIVE);
	cl_freelook = Cvar_Get( "cl_freelook", "1", CVAR_ARCHIVE );

	// 0: legacy mouse acceleration
	// 1: new implementation
	cl_mouseAccelStyle = Cvar_Get( "cl_mouseAccelStyle", "0", CVAR_ARCHIVE );
	// offset for the power function (for style 1, ignored otherwise)
	// this should be set to the max rate value
	cl_mouseAccelOffset = Cvar_Get( "cl_mouseAccelOffset", "5", CVAR_ARCHIVE );
	Cvar_CheckRange(cl_mouseAccelOffset, 0.001f, 50000.0f, qfalse);
	// the most style 0 takes the sensitivity to, 0 for no limit
	cl_mouseAccelLimit = Cvar_Get( "cl_mouseAccelLimit", "0", CVAR_ARCHIVE );
	Cvar_CheckRange(cl_mouseAccelLimit, 0.0f, 100.0f, qfalse);

	cl_showMouseRate = Cvar_Get ("cl_showmouserate", "0", 0);

	cl_allowDownload = Cvar_Get ("cl_allowDownload", "1", CVAR_ARCHIVE_ND);
	Cvar_SetDescription( cl_allowDownload,
		"Whether to download the pak files a server has and you don't\n"
		"A map's or mod's pak files (.pk3) come from the server's web address (sv_dlURL) or from the "
		"server itself. They go into the content cache, which keeps them within cl_contentCacheMegs and "
		"loads them only while a server that uses them is connected. 0 joins without them, if the "
		"server lets you.\n"
		"1 = on\n"
		"2 = no web, added to 1: only from the server itself\n"
		"4 = no direct, added to 1: only from sv_dlURL\n"
		"16 = no fast download, added to 1: from sv_dlURL or the classic way" );
	cl_autoReconnect = Cvar_Get( "cl_autoReconnect", "1", CVAR_ARCHIVE_ND );
	Cvar_SetDescription( cl_autoReconnect,
		"Whether to reconnect by itself when a server says it's restarting\n"
		"The server's goodbye ends \"Type /reconnect in a few seconds.\" The client waits for it to "
		"come back, for up to a minute, and joins it again; closing the message stops it. 0 leaves you "
		"at the menu with the message, as other clients do.\n"
		"0 = off\n"
		"1 = on" );
	// what the client reports, which the menus read and only it writes
	Cvar_Get( "cl_downloadName", "", CVAR_ROM );
	Cvar_Get( "cl_downloadSize", "0", CVAR_ROM );
	Cvar_Get( "cl_downloadCount", "0", CVAR_ROM );
	Cvar_Get( "cl_downloadTime", "0", CVAR_ROM );
	CL_ContentInit();
	Cvar_Get( "cl_currentServerAddress", "", CVAR_ROM );
	cl_movesByFrame = Cvar_Get( "cl_movesByFrame", "0", CVAR_ROM );
	Cvar_SetDescription( cl_movesByFrame, "For the menus: 1 in a match on a server that moves the player "
		"by the frame (pmove_fixed 0 or none, and not CPMA), where com_maxfps -1 and -2 hold 125" );
	// the client's word to the renderer that the ui fills the screen
	Cvar_Get( "r_uiFullScreen", "0", CVAR_ROM );

	cl_conXOffset = Cvar_Get ("cl_conXOffset", "0", 0);
#ifdef __APPLE__
	// In game video is REALLY slow in Mac OS X right now due to driver slowness
	cl_inGameVideo = Cvar_Get ("r_inGameVideo", "0", CVAR_ARCHIVE);
#else
	cl_inGameVideo = Cvar_Get ("r_inGameVideo", "1", CVAR_ARCHIVE);
#endif

	cl_serverStatusResendTime = Cvar_Get ("cl_serverStatusResendTime", "750", 0);

	// init autoswitch so the ui will have it correctly even
	// if the cgame hasn't been started
	Cvar_Get ("cg_autoswitch", "1", CVAR_ARCHIVE);

	m_pitch = Cvar_Get ("m_pitch", "0.022", CVAR_ARCHIVE);
	m_yaw = Cvar_Get ("m_yaw", "0.022", CVAR_ARCHIVE);
	m_forward = Cvar_Get ("m_forward", "0.25", CVAR_ARCHIVE);
	m_side = Cvar_Get ("m_side", "0.25", CVAR_ARCHIVE);
#ifdef __APPLE__
	// Input is jittery on OS X w/o this
	m_filter = Cvar_Get ("m_filter", "1", CVAR_ARCHIVE);
#else
	m_filter = Cvar_Get ("m_filter", "0", CVAR_ARCHIVE);
#endif

	j_pitch =        Cvar_Get ("j_pitch",        "0.022", CVAR_ARCHIVE);
	j_yaw =          Cvar_Get ("j_yaw",          "-0.022", CVAR_ARCHIVE);
	j_forward =      Cvar_Get ("j_forward",      "-0.25", CVAR_ARCHIVE);
	j_side =         Cvar_Get ("j_side",         "0.25", CVAR_ARCHIVE);
	j_up =           Cvar_Get ("j_up",           "0", CVAR_ARCHIVE);

	j_pitch_axis =   Cvar_Get ("j_pitch_axis",   "3", CVAR_ARCHIVE);
	j_yaw_axis =     Cvar_Get ("j_yaw_axis",     "2", CVAR_ARCHIVE);
	j_forward_axis = Cvar_Get ("j_forward_axis", "1", CVAR_ARCHIVE);
	j_side_axis =    Cvar_Get ("j_side_axis",    "0", CVAR_ARCHIVE);
	j_up_axis =      Cvar_Get ("j_up_axis",      "4", CVAR_ARCHIVE);

	Cvar_CheckRange(j_pitch_axis, 0, MAX_JOYSTICK_AXIS-1, qtrue);
	Cvar_CheckRange(j_yaw_axis, 0, MAX_JOYSTICK_AXIS-1, qtrue);
	Cvar_CheckRange(j_forward_axis, 0, MAX_JOYSTICK_AXIS-1, qtrue);
	Cvar_CheckRange(j_side_axis, 0, MAX_JOYSTICK_AXIS-1, qtrue);
	Cvar_CheckRange(j_up_axis, 0, MAX_JOYSTICK_AXIS-1, qtrue);

	cl_motdString = Cvar_Get( "cl_motdString", "", CVAR_ROM );

	Cvar_Get( "cl_maxPing", "800", CVAR_ARCHIVE );

	cl_lanForcePackets = Cvar_Get ("cl_lanForcePackets", "1", CVAR_ARCHIVE);

	cl_guidServerUniq = Cvar_Get ("cl_guidServerUniq", "1", CVAR_ARCHIVE | CVAR_PROTECTED);

	// protected, so a server can't point the browser at a master of its own
	cl_masters = Cvar_Get( "cl_masters", "master.maverickservers.com master0.excessiveplus.net dpmaster.deathmask.net",
		CVAR_ARCHIVE_ND | CVAR_PROTECTED );
	Cvar_SetDescription( cl_masters,
		"More master servers the server browser asks, up to 8 addresses separated by spaces. Only this client asks "
		"them: no server lists itself on them" );

	// private and protected, as it's a history of where the player played:
	// a server's game code can neither read it nor change it
	cl_recentServers = Cvar_Get( "cl_recentServers", "", CVAR_ARCHIVE_ND | CVAR_PROTECTED | CVAR_PRIVATE );
	Cvar_SetDescription( cl_recentServers,
		"The servers this client joined lately, newest first, which the server browser lists. "
		"Empty it, or use recentservers_clear, to forget them" );

	// ~ and `, as keys and characters
	cl_consoleKeys = Cvar_Get( "cl_consoleKeys", "~ ` 0x7e 0x60", CVAR_ARCHIVE);

	// userinfo
	Cvar_Get ("name", "UnnamedPlayer", CVAR_USERINFO | CVAR_ARCHIVE );
	cl_rate = Cvar_Get ("rate", "90000", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_Get ("snaps", "60", CVAR_USERINFO | CVAR_ARCHIVE_ND );
	Cvar_Get ("model", "sarge", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_Get ("headmodel", "sarge", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_Get ("team_model", "james", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_Get ("team_headmodel", "*james", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_SetDescription( Cvar_Get ("g_redTeam", "Stroggs", CVAR_SERVERINFO | CVAR_ARCHIVE),
		"Red team's name, in Team Arena only\n"
		"Team Arena's game code, ours included, shows it, and takes the red team's player models and base "
		"textures from a folder of that name. The base game doesn't use it." );
	Cvar_SetDescription( Cvar_Get ("g_blueTeam", "Pagans", CVAR_SERVERINFO | CVAR_ARCHIVE),
		"Blue team's name, in Team Arena only\n"
		"Team Arena's game code, ours included, shows it, and takes the blue team's player models and base "
		"textures from a folder of that name. The base game doesn't use it." );
	Cvar_Get ("color1",  "4", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_Get ("color2", "5", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_Get ("handicap", "100", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_Get ("teamtask", "0", CVAR_USERINFO );
	Cvar_Get ("sex", "male", CVAR_USERINFO | CVAR_ARCHIVE );
	Cvar_Get ("cl_anonymous", "0", CVAR_USERINFO | CVAR_ARCHIVE );

	Cvar_Get ("password", "", CVAR_USERINFO | CVAR_PRIVATE);
	Cvar_Get ("cg_predictItems", "1", CVAR_USERINFO | CVAR_ARCHIVE );

#ifdef USE_MUMBLE
	cl_useMumble = Cvar_Get ("cl_useMumble", "0", CVAR_ARCHIVE | CVAR_LATCH);
	cl_mumbleScale = Cvar_Get ("cl_mumbleScale", "0.0254", CVAR_ARCHIVE);
#endif

#ifdef USE_VOIP
	cl_voipSend = Cvar_Get ("cl_voipSend", "0", 0);
	cl_voipSendTarget = Cvar_Get ("cl_voipSendTarget", "spatial", 0);
	cl_voipGainDuringCapture = Cvar_Get ("cl_voipGainDuringCapture", "0.2", CVAR_ARCHIVE);
	cl_voipCaptureMult = Cvar_Get ("cl_voipCaptureMult", "2.0", CVAR_ARCHIVE);
	cl_voipUseVAD = Cvar_Get ("cl_voipUseVAD", "0", CVAR_ARCHIVE);
	cl_voipVADThreshold = Cvar_Get ("cl_voipVADThreshold", "0.25", CVAR_ARCHIVE);
	cl_voipShowMeter = Cvar_Get ("cl_voipShowMeter", "1", CVAR_ARCHIVE);

	cl_voip = Cvar_Get ("cl_voip", "1", CVAR_ARCHIVE);
	Cvar_CheckRange( cl_voip, 0, 1, qtrue );
	cl_voipProtocol = Cvar_Get ("cl_voipProtocol", CL_VoipOn() ? "opus" : "", CVAR_USERINFO | CVAR_ROM);
#endif

#ifdef USE_HTTP
	if(!CL_HTTP_Init()) {
		Com_Printf("WARNING: couldn't initialize HTTP download support\n");
	}
#endif

	// cgame might not be initialized before menu is used
	Cvar_Get ("cg_viewsize", "100", CVAR_ARCHIVE );
	// Make sure cg_stereoSeparation is zero as that variable is deprecated and should not be used anymore.
	Cvar_Get ("cg_stereoSeparation", "0", CVAR_ROM);

	//
	// register our commands
	//
	Cmd_AddCommand ("cmd", CL_ForwardToServer_f);
	Cmd_AddCommand ("configstrings", CL_Configstrings_f);
	Cmd_AddCommand ("clientinfo", CL_Clientinfo_f);
	Cmd_AddCommand ("snd_restart", CL_Snd_Restart_f);
	Cmd_AddCommand ("vid_restart", CL_Vid_Restart_f);
	Cmd_AddCommand ("disconnect", CL_Disconnect_f);
	Cmd_AddCommand ("record", CL_Record_f);
	Cmd_AddCommand ("demo", CL_PlayDemo_f);
	Cmd_SetCommandCompletionFunc( "demo", CL_CompleteDemoName );
	Cmd_AddCommand ("demoinfo", CL_DemoInfo_f);
	Cmd_AddCommand ("cinematic", CL_PlayCinematic_f);
	Cmd_AddCommand ("stoprecord", CL_StopRecord_f);
	Cmd_AddCommand ("connect", CL_Connect_f);
#if defined( __EMSCRIPTEN__ ) && defined( OMNIFRAG_TEST_BUILD )
	Cmd_AddCommand( "rtc_connect", CL_RtcConnect_f );
#endif
	Cmd_AddCommand ("reconnect", CL_Reconnect_f);
	Cmd_AddCommand( "acceptkey", CL_AcceptKey_f );
	Cmd_AddCommand ("localservers", CL_LocalServers_f);
	Cmd_AddCommand ("globalservers", CL_GlobalServers_f);
	Cmd_AddCommand ("recentservers_clear", CL_RecentServersClear_f);
	Cmd_AddCommand ("rcon", CL_Rcon_f);
	Cmd_SetCommandCompletionFunc( "rcon", CL_CompleteRcon );
	Cmd_AddCommand ("ping", CL_Ping_f );
	Cmd_AddCommand ("serverstatus", CL_ServerStatus_f );
	Cmd_AddCommand ("showip", CL_ShowIP_f );
	Cmd_AddCommand ("fs_openedList", CL_OpenedPK3List_f );
	Cmd_AddCommand ("fs_referencedList", CL_ReferencedPK3List_f );
	Cmd_AddCommand ("model", CL_SetModel_f );
	Cmd_AddCommand ("video", CL_Video_f );
	Cmd_AddCommand ("stopvideo", CL_StopVideo_f );
	if( !com_dedicated->integer ) {
		Cmd_AddCommand ("sayto", CL_Sayto_f );
		Cmd_SetCommandCompletionFunc( "sayto", CL_CompletePlayerName );
	}
	CL_InitRef();

	SCR_Init ();

//	Cbuf_Execute ();

	Cvar_Set( "cl_running", "1" );

	CL_GenerateQKey();
	Cvar_Get( "cl_guid", "", CVAR_USERINFO | CVAR_ROM | CVAR_PRIVATE );
	CL_UpdateGUID( NULL, 0 );

	// once the configs have set its bound
	Content_Cache_Init();

	Com_Printf( "----- Client Initialization Complete -----\n" );
}


/*
===============
CL_Shutdown

===============
*/
void CL_Shutdown(char *finalmsg, qboolean disconnect, qboolean quit)
{
	static qboolean recursive = qfalse;
	
	// check whether the client is running at all.
	if(!(com_cl_running && com_cl_running->integer))
		return;
	
	Com_Printf( "----- Client Shutdown (%s) -----\n", finalmsg );

	if ( recursive ) {
		Com_Printf( "WARNING: Recursive shutdown\n" );
		return;
	}
	recursive = qtrue;

	noGameRestart = quit;

	if(disconnect)
		CL_Disconnect(!quit);

	CL_TouchLogStop( );
	
	CL_ClearMemory(qtrue);
	CL_Snd_Shutdown();
	Content_Cache_Shutdown();

#ifdef USE_HTTP
	CL_HTTP_Shutdown();
#endif

	Cmd_RemoveCommand ("cmd");
	Cmd_RemoveCommand ("configstrings");
	Cmd_RemoveCommand ("clientinfo");
	Cmd_RemoveCommand ("snd_restart");
	Cmd_RemoveCommand ("vid_restart");
	Cmd_RemoveCommand ("disconnect");
	Cmd_RemoveCommand ("record");
	Cmd_RemoveCommand ("demo");
	Cmd_RemoveCommand ("demoinfo");
	Cmd_RemoveCommand ("cinematic");
	Cmd_RemoveCommand ("stoprecord");
	Cmd_RemoveCommand ("connect");
#if defined( __EMSCRIPTEN__ ) && defined( OMNIFRAG_TEST_BUILD )
	Cmd_RemoveCommand( "rtc_connect" );
#endif
	Cmd_RemoveCommand ("reconnect");
	Cmd_RemoveCommand( "acceptkey" );
	Cmd_RemoveCommand ("localservers");
	Cmd_RemoveCommand ("globalservers");
	Cmd_RemoveCommand ("recentservers_clear");
	Cmd_RemoveCommand ("rcon");
	Cmd_RemoveCommand ("ping");
	Cmd_RemoveCommand ("serverstatus");
	Cmd_RemoveCommand ("showip");
	Cmd_RemoveCommand ("fs_openedList");
	Cmd_RemoveCommand ("fs_referencedList");
	Cmd_RemoveCommand ("model");
	Cmd_RemoveCommand ("video");
	Cmd_RemoveCommand ("stopvideo");

	CL_ShutdownInput();
	Con_Shutdown();

	Cvar_Set( "cl_running", "0" );

	recursive = qfalse;

	Com_Memset( &cls, 0, sizeof( cls ) );
	Key_SetCatcher( 0 );

	Com_Printf( "-----------------------\n" );

}

/*
===================
CL_GetInfoRequest

getinfo, asking for the content protocol's keys too, which a classic
server leaves out
===================
*/
static const char *CL_GetInfoRequest( void ) {
	return va( "getinfo xxx ofx=%x", OFX_BUILD );
}

/*
===================
CL_ContentReady

Whether this client holds the content manifest with that hash, from an
earlier visit, and every pak it requires: one of the game's own by its
checksum, and the rest in the content cache or the pak index by hash, or
installed with the same checksum, size and name (section 9.1,
FS_HasInstalledPak). A server list asks again and again as it
refreshes, so an answer stands for a few seconds. It holds more answers
than there are pings out, since the ui asks about every ping each frame
(CL_GetPing)
===================
*/
#define READY_CACHE_SIZE	( MAX_PINGREQUESTS * 2 )
#define READY_CACHE_MSEC	10000

static qboolean CL_ContentReady( const byte sha256[SHA256_DIGEST_SIZE] ) {
	static struct {
		byte		sha256[SHA256_DIGEST_SIZE];
		int			time;
		qboolean	ready;
	} answers[READY_CACHE_SIZE];
	static int		next;
	byte			*data;
	ofcmHeader_t	header;
	ofcmEntry_t		entry;
	char			ospath[MAX_OSPATH];
	qboolean		ready;
	int				i, length, now = Sys_Milliseconds();

	for ( i = 0; i < READY_CACHE_SIZE; i++ ) {
		if ( answers[i].time && now - answers[i].time < READY_CACHE_MSEC
			&& !memcmp( answers[i].sha256, sha256, SHA256_DIGEST_SIZE ) ) {
			return answers[i].ready;
		}
	}

	ready = qfalse;
	if ( ( data = Content_Manifest_Load( sha256, FS_ValidDownloadPak, qfalse, &length, &header ) ) != NULL ) {
		ready = qtrue;
		for ( i = 0; ready && i < header.numRequired; i++ ) {
			OFCM_ReadEntry( data, i, &entry );
			if ( entry.flags & OFCM_FLAG_OWN ) {
				ready = FS_HasInstalledPak( &entry );
			} else {
				ready = Content_Cache_FindSHA256( entry.sha256, ospath, sizeof( ospath ) ) >= 0 ||
					Content_PakIndex_FindSHA256( entry.sha256 ) || FS_HasInstalledPak( &entry );
			}
		}
		free( data );
	}

	Com_Memcpy( answers[next].sha256, sha256, SHA256_DIGEST_SIZE );
	answers[next].time = now ? now : 1;
	answers[next].ready = ready;
	next = ( next + 1 ) % READY_CACHE_SIZE;
	return ready;
}

/*
===================
CL_ReadServerContent

The content keys of an infoResponse, as OFD_ReadInfoContent takes them,
from a server whose ofx has the content protocol: whether they hold, and
then the required bytes and whether this client is ready for them
===================
*/
static qboolean CL_ReadServerContent( const char *info, uint64_t *required, qboolean *ready ) {
	byte		sha256[SHA256_DIGEST_SIZE];
	uint32_t	bits;

	*ready = qfalse;
	if ( !Com_ParseExtensionBits( Info_ValueForKey( info, "ofx" ), &bits ) || !( bits & OFX_CONTENT )
		|| !OFD_ReadInfoContent( Info_ValueForKey( info, "ofm" ), Info_ValueForKey( info, "ofr" ),
		sha256, required ) ) {
		return qfalse;
	}
	*ready = CL_ContentReady( sha256 );
	return qtrue;
}

/*
===================
CL_SetServerContent
===================
*/
static void CL_SetServerContent( serverInfo_t *server, const char *info ) {
	server->contentKnown = CL_ReadServerContent( info, &server->contentRequired, &server->contentReady );
}

/*
===================
CL_SetContentKeys

The content keys the ui reads of a server (download-protocol.md section
3.3): ofr, the bytes to fetch at most, and ofready, whether nothing is,
both once its keys are known and checked, and neither otherwise, whatever
the server gave
===================
*/
void CL_SetContentKeys( char *info, qboolean known, uint64_t required, qboolean ready ) {
	if ( known ) {
		Info_SetValueForKey( info, "ofr", va( "%llu", (unsigned long long)required ) );
		Info_SetValueForKey( info, "ofready", ready ? "1" : "0" );
	} else {
		Info_RemoveKey( info, "ofr" );
		Info_RemoveKey( info, "ofready" );
	}
}

/*
===================
CL_SetPingContent

A ping's info, which q3_ui shows as it came (trap_LAN_GetPingInfo), with
the content keys as LAN_GetServerInfo gives them
===================
*/
static void CL_SetPingContent( char *info ) {
	uint64_t	required = 0;
	qboolean	ready;
	qboolean	known;

	// read the keys before passing them: the order a call's arguments
	// are evaluated in is unspecified
	known = CL_ReadServerContent( info, &required, &ready );
	CL_SetContentKeys( info, known, required, ready );
}

static void CL_SetServerInfo(serverInfo_t *server, const char *info, int ping) {
	const char *humans;

	if (server) {
		if (info) {
			server->clients = atoi(Info_ValueForKey(info, "clients"));
			Q_strncpyz(server->hostName,Info_ValueForKey(info, "hostname"), MAX_HOSTNAME_LENGTH);
			Q_strncpyz(server->mapName, Info_ValueForKey(info, "mapname"), MAX_NAME_LENGTH);
			server->maxClients = atoi(Info_ValueForKey(info, "sv_maxclients"));
			Q_strncpyz(server->game,Info_ValueForKey(info, "game"), MAX_NAME_LENGTH);
			server->gameType = atoi(Info_ValueForKey(info, "gametype"));
			server->netType = atoi(Info_ValueForKey(info, "nettype"));
			server->minPing = atoi(Info_ValueForKey(info, "minping"));
			server->maxPing = atoi(Info_ValueForKey(info, "maxping"));
			server->punkbuster = atoi(Info_ValueForKey(info, "punkbuster"));
			// -1 for a server that doesn't count its human players
			humans = Info_ValueForKey(info, "g_humanplayers");
			server->g_humanplayers = *humans ? atoi(humans) : -1;
			server->g_needpass = atoi(Info_ValueForKey(info, "g_needpass"));
			CL_SetServerContent( server, info );
		}
		server->ping = ping;
	}
}

static void CL_SetServerInfoByAddress(netadr_t from, const char *info, int ping) {
	static const int sources[] = { AS_LOCAL, AS_GLOBAL, AS_FAVORITES, AS_RECENT };
	serverInfo_t *servers;
	int i, j, *count, max;

	for (j = 0; j < (int)ARRAY_LEN(sources); j++) {
		servers = CL_GetServerList(sources[j], &count, &max);
		for (i = 0; i < max; i++) {
			if (NET_CompareAdr(from, servers[i].adr)) {
				CL_SetServerInfo(&servers[i], info, ping);
			}
		}
	}
}

/*
===================
CL_ServerInfoPacket
===================
*/
void CL_ServerInfoPacket( netadr_t from, msg_t *msg ) {
	int		i, type;
	char	info[MAX_INFO_STRING];
	char	*infoString;
	int		prot;
	char	*gamename;
	qboolean gameMismatch;

	infoString = MSG_ReadString( msg );

	// if this isn't the correct gamename, ignore it
	gamename = Info_ValueForKey( infoString, "gamename" );

#ifdef LEGACY_PROTOCOL
	// gamename is optional for legacy protocol
	if (com_legacyprotocol->integer && !*gamename)
		gameMismatch = qfalse;
	else
#endif
		gameMismatch = !*gamename || strcmp(gamename, com_gamename->string) != 0;

	if (gameMismatch)
	{
		Com_DPrintf( "Game mismatch in info packet: %s\n", infoString );
		return;
	}

	// if this isn't the correct protocol version, ignore it
	prot = atoi( Info_ValueForKey( infoString, "protocol" ) );

	if(prot != com_protocol->integer
#ifdef LEGACY_PROTOCOL
	   && prot != com_legacyprotocol->integer
#endif
	  )
	{
		Com_DPrintf( "Different protocol info packet: %s\n", infoString );
		return;
	}

	// iterate servers waiting for ping response
	for (i=0; i<MAX_PINGREQUESTS; i++)
	{
		if ( cl_pinglist[i].adr.port && !cl_pinglist[i].time && NET_CompareAdr( from, cl_pinglist[i].adr ) )
		{
			// calc ping time
			cl_pinglist[i].time = Sys_Milliseconds() - cl_pinglist[i].start;
			Com_DPrintf( "ping time %dms from %s\n", cl_pinglist[i].time, NET_AdrToString( from ) );

			// save of info
			Q_strncpyz( cl_pinglist[i].info, infoString, sizeof( cl_pinglist[i].info ) );

			// tack on the net type
			// NOTE: make sure these types are in sync with the netnames strings in the UI
			switch (from.type)
			{
				case NA_BROADCAST:
				case NA_IP:
					type = 1;
					break;
				case NA_IP6:
					type = 2;
					break;
				default:
					type = 0;
					break;
			}
			Info_SetValueForKey( cl_pinglist[i].info, "nettype", va("%d", type) );
			CL_SetPingContent( cl_pinglist[i].info );
			CL_SetServerInfoByAddress(from, infoString, cl_pinglist[i].time);

			return;
		}
	}

	// if not just sent a local broadcast or pinging local servers
	if (cls.pingUpdateSource != AS_LOCAL) {
		return;
	}

	for ( i = 0 ; i < MAX_OTHER_SERVERS ; i++ ) {
		// empty slot
		if ( cls.localServers[i].adr.port == 0 ) {
			break;
		}

		// avoid duplicate
		if ( NET_CompareAdr( from, cls.localServers[i].adr ) ) {
			return;
		}
	}

	if ( i == MAX_OTHER_SERVERS ) {
		Com_DPrintf( "MAX_OTHER_SERVERS hit, dropping infoResponse\n" );
		return;
	}

	// add this to the list
	cls.numlocalservers = i+1;
	CL_InitServerInfo( &cls.localServers[i], &from );

	Q_strncpyz( info, infoString, MAX_INFO_STRING );
	if (strlen(info)) {
		if (info[strlen(info)-1] != '\n') {
			Q_strcat(info, sizeof(info), "\n");
		}
		Com_Printf( "%s: %s", NET_AdrToStringwPort( from ), info );
	}
}

/*
===================
CL_GetServerStatus
===================
*/
serverStatus_t *CL_GetServerStatus( netadr_t from ) {
	int i, oldest, oldestTime;

	for (i = 0; i < MAX_SERVERSTATUSREQUESTS; i++) {
		if ( NET_CompareAdr( from, cl_serverStatusList[i].address ) ) {
			return &cl_serverStatusList[i];
		}
	}
	for (i = 0; i < MAX_SERVERSTATUSREQUESTS; i++) {
		if ( cl_serverStatusList[i].retrieved ) {
			return &cl_serverStatusList[i];
		}
	}
	oldest = -1;
	oldestTime = 0;
	for (i = 0; i < MAX_SERVERSTATUSREQUESTS; i++) {
		if (oldest == -1 || cl_serverStatusList[i].startTime < oldestTime) {
			oldest = i;
			oldestTime = cl_serverStatusList[i].startTime;
		}
	}
	return &cl_serverStatusList[oldest];
}

/*
===================
CL_ServerStatus
===================
*/
int CL_ServerStatus( char *serverAddress, char *serverStatusString, int maxLen ) {
	int i;
	netadr_t	to;
	serverStatus_t *serverStatus;

	// if no server address then reset all server status requests
	if ( !serverAddress ) {
		for (i = 0; i < MAX_SERVERSTATUSREQUESTS; i++) {
			cl_serverStatusList[i].address.port = 0;
			cl_serverStatusList[i].retrieved = qtrue;
		}
		return qfalse;
	}
	// get the address
	if ( !NET_StringToAdr( serverAddress, &to, NA_UNSPEC) ) {
		return qfalse;
	}
	serverStatus = CL_GetServerStatus( to );
	// if no server status string then reset the server status request for this address,
	// letting go of its answer, so the next request asks the server again; with none
	// for it, the request reset is the one to reuse, unless it's a console serverstatus
	// still waiting for its answer
	if ( !serverStatusString ) {
		if ( NET_CompareAdr( to, serverStatus->address ) ) {
			serverStatus->address.port = 0;
		} else if ( serverStatus->print && serverStatus->pending ) {
			return qfalse;
		}
		serverStatus->retrieved = qtrue;
		return qfalse;
	}

	// if this server status request has the same address
	if ( NET_CompareAdr( to, serverStatus->address) ) {
		// if we received a response for this server status request
		if (!serverStatus->pending) {
			Q_strncpyz(serverStatusString, serverStatus->string, maxLen);
			serverStatus->retrieved = qtrue;
			serverStatus->startTime = 0;
			return qtrue;
		}
		// resend the request regularly
		else if ( serverStatus->startTime < Com_Milliseconds() - cl_serverStatusResendTime->integer ) {
			serverStatus->print = qfalse;
			serverStatus->pending = qtrue;
			serverStatus->retrieved = qfalse;
			serverStatus->time = 0;
			serverStatus->startTime = Com_Milliseconds();
			NET_OutOfBandPrint( NS_CLIENT, to, "getstatus" );
			return qfalse;
		}
	}
	// if retrieved
	else if ( serverStatus->retrieved ) {
		serverStatus->address = to;
		serverStatus->print = qfalse;
		serverStatus->pending = qtrue;
		serverStatus->retrieved = qfalse;
		serverStatus->startTime = Com_Milliseconds();
		serverStatus->time = 0;
		NET_OutOfBandPrint( NS_CLIENT, to, "getstatus" );
		return qfalse;
	}
	return qfalse;
}

/*
===================
CL_ServerStatusResponse
===================
*/
void CL_ServerStatusResponse( netadr_t from, msg_t *msg ) {
	char	*s;
	char	info[MAX_INFO_STRING];
	int		i, l, score, ping;
	int		len;
	serverStatus_t *serverStatus;

	serverStatus = NULL;
	for (i = 0; i < MAX_SERVERSTATUSREQUESTS; i++) {
		if ( NET_CompareAdr( from, cl_serverStatusList[i].address ) ) {
			serverStatus = &cl_serverStatusList[i];
			break;
		}
	}
	// if we didn't request this server status
	if (!serverStatus) {
		return;
	}

	s = MSG_ReadStringLine( msg );

	len = 0;
	Com_sprintf(&serverStatus->string[len], sizeof(serverStatus->string)-len, "%s", s);

	if (serverStatus->print) {
		Com_Printf("Server settings:\n");
		// print cvars
		while (*s) {
			for (i = 0; i < 2 && *s; i++) {
				if (*s == '\\')
					s++;
				l = 0;
				while (*s) {
					info[l++] = *s;
					if (l >= MAX_INFO_STRING-1)
						break;
					s++;
					if (*s == '\\') {
						break;
					}
				}
				info[l] = '\0';
				if (i) {
					Com_Printf("%s\n", info);
				}
				else {
					Com_Printf("%-24s", info);
				}
			}
		}
	}

	len = strlen(serverStatus->string);
	Com_sprintf(&serverStatus->string[len], sizeof(serverStatus->string)-len, "\\");

	if (serverStatus->print) {
		Com_Printf("\nPlayers:\n");
		Com_Printf("num: score: ping: name:\n");
	}
	for (i = 0, s = MSG_ReadStringLine( msg ); *s; s = MSG_ReadStringLine( msg ), i++) {

		len = strlen(serverStatus->string);
		Com_sprintf(&serverStatus->string[len], sizeof(serverStatus->string)-len, "\\%s", s);

		if (serverStatus->print) {
			score = ping = 0;
			sscanf(s, "%d %d", &score, &ping);
			s = strchr(s, ' ');
			if (s)
				s = strchr(s+1, ' ');
			if (s)
				s++;
			else
				s = "unknown";
			Com_Printf("%-2d   %-3d    %-3d   %s\n", i, score, ping, s );
		}
	}
	len = strlen(serverStatus->string);
	Com_sprintf(&serverStatus->string[len], sizeof(serverStatus->string)-len, "\\");

	serverStatus->time = Com_Milliseconds();
	serverStatus->address = from;
	serverStatus->pending = qfalse;
	if (serverStatus->print) {
		serverStatus->retrieved = qtrue;
	}
}

/*
==================
CL_LocalServers_f
==================
*/
void CL_LocalServers_f( void ) {
	char		message[64];
	const char	*failure;
	int			i, j;
	netadr_t	to;

	Com_Printf( "Scanning for servers on the local network...\n");

	// reset the list, waiting for response
	cls.numlocalservers = 0;
	cls.pingUpdateSource = AS_LOCAL;

	for (i = 0; i < MAX_OTHER_SERVERS; i++) {
		qboolean b = cls.localServers[i].visible;
		Com_Memset(&cls.localServers[i], 0, sizeof(cls.localServers[i]));
		cls.localServers[i].visible = b;
	}
	Com_Memset( &to, 0, sizeof( to ) );

	// The 'xxx' in the message is a challenge that will be echoed back
	// by the server.  We don't care about that here, but master servers
	// can use that to prevent spoofed server responses from invalid ip
	Com_sprintf( message, sizeof( message ), "\377\377\377\377%s", CL_GetInfoRequest() );

	// an earlier failure isn't this scan's
	NET_TakeBroadcastFailure();

	// send each message twice in case one is dropped
	for ( i = 0 ; i < 2 ; i++ ) {
		// send a broadcast packet on each server port
		// we support multiple server ports so a single machine
		// can nicely run multiple servers
		for ( j = 0 ; j < NUM_SERVER_PORTS ; j++ ) {
			to.port = BigShort( (short)(PORT_SERVER + j) );

			to.type = NA_BROADCAST;
			NET_SendPacket( NS_CLIENT, strlen( message ), message, to );
			to.type = NA_MULTICAST6;
			NET_SendPacket( NS_CLIENT, strlen( message ), message, to );
		}
	}

	failure = NET_TakeBroadcastFailure();
	if ( failure ) {
		Com_Printf( "Couldn't scan the local network: %s\n", failure );
	}
}

/*
==================
CL_RequestServers

Asks a master for its list of servers
==================
*/
static void CL_RequestServers( const char *masteraddress, const char *protocol, const char *keywords ) {
	netadr_t	to;
	int			i;
	char		command[1024];

	// reset the list, waiting for response
	// -1 is used to distinguish a "no response"

	i = NET_StringToAdr(masteraddress, &to, NA_UNSPEC);
	
	if(!i)
	{
		Com_Printf( "CL_RequestServers: Error: could not resolve address of master %s\n", masteraddress);
		return;	
	}
	else if(i == 2)
		to.port = BigShort(PORT_MASTER);

	Com_Printf("Requesting servers from %s (%s)...\n", masteraddress, NET_AdrToStringwPort(to));

	cls.numglobalservers = -1;
	cls.pingUpdateSource = AS_GLOBAL;

	// Use the extended query for IPv6 masters
	if (to.type == NA_IP6 || to.type == NA_MULTICAST6)
	{
		int v4enabled = Cvar_VariableIntegerValue("net_enabled") & NET_ENABLEV4;
		
		if(v4enabled)
		{
			Com_sprintf(command, sizeof(command), "getserversExt %s %s",
				com_gamename->string, protocol);
		}
		else
		{
			Com_sprintf(command, sizeof(command), "getserversExt %s %s ipv6",
				com_gamename->string, protocol);
		}
	}
	else if ( !Q_stricmp( com_gamename->string, LEGACY_MASTER_GAMENAME ) )
		Com_sprintf(command, sizeof(command), "getservers %s",
			protocol);
	else
		Com_sprintf(command, sizeof(command), "getservers %s %s",
			com_gamename->string, protocol);

	if (*keywords)
	{
		Q_strcat(command, sizeof(command), " ");
		Q_strcat(command, sizeof(command), keywords);
	}

	NET_OutOfBandPrint( NS_SERVER, to, "%s", command );
}

/*
==================
CL_GlobalServers_f

Originally master 0 was Internet and master 1 was MPlayer.
ioquake3 2008; added support for requesting five separate master servers using 0-4.
ioquake3 2017; made master 0 fetch all master servers and 1-5 request a single master server.
Master 0 also asks cl_masters' addresses, which only the client knows.
==================
*/
void CL_GlobalServers_f( void ) {
	int			i, masterNum, extra;
	char		command[1024], protocol[MAX_TOKEN_CHARS], keywords[MAX_STRING_CHARS];
	char		masters[MAX_STRING_CHARS], *masteraddress, *list;
	
	if (Cmd_Argc() < 3 || (masterNum = atoi(Cmd_Argv(1))) < 0 || masterNum > MAX_MASTER_SERVERS)
	{
		Com_Printf("usage: globalservers <master# 0-%d> <protocol> [keywords]\n", MAX_MASTER_SERVERS);
		return;	
	}
	// copied, as is cl_masters: each request prints, and a print hook may
	// run another command or set a cvar
	Q_strncpyz( protocol, Cmd_Argv( 2 ), sizeof( protocol ) );
	Q_strncpyz( keywords, Cmd_ArgsFrom( 3 ), sizeof( keywords ) );

	// request from all master servers
	if ( masterNum == 0 ) {
		int numAddress = 0;

		for ( i = 1; i <= MAX_MASTER_SERVERS; i++ ) {
			sprintf(command, "sv_master%d", i);
			masteraddress = Cvar_VariableString(command);

			if(!*masteraddress)
				continue;

			numAddress++;
			CL_RequestServers( masteraddress, protocol, keywords );
		}

		Q_strncpyz( masters, cl_masters->string, sizeof( masters ) );
		list = masters;
		for ( extra = 0; *( masteraddress = COM_Parse( &list ) ); extra++ ) {
			if ( extra == MAX_EXTRA_MASTERS ) {
				Com_Printf( "CL_GlobalServers_f: only the first %d of cl_masters are asked\n", MAX_EXTRA_MASTERS );
				break;
			}
			numAddress++;
			CL_RequestServers( masteraddress, protocol, keywords );
		}

		if ( !numAddress ) {
			Com_Printf( "CL_GlobalServers_f: Error: No master server addresses.\n");
		}
		return;
	}

	sprintf(command, "sv_master%d", masterNum);
	masteraddress = Cvar_VariableString(command);
	
	if(!*masteraddress)
	{
		Com_Printf( "CL_GlobalServers_f: Error: No master server address given.\n");
		return;	
	}

	CL_RequestServers( masteraddress, protocol, keywords );
}


/*
==================
CL_GetPing
==================
*/
void CL_GetPing( int n, char *buf, int buflen, int *pingtime )
{
	const char	*str;
	int		time;
	int		maxPing;

	if (n < 0 || n >= MAX_PINGREQUESTS || !cl_pinglist[n].adr.port)
	{
		// empty or invalid slot
		buf[0]    = '\0';
		*pingtime = 0;
		return;
	}

	str = NET_AdrToStringwPort( cl_pinglist[n].adr );
	Q_strncpyz( buf, str, buflen );

	time = cl_pinglist[n].time;
	if (!time)
	{
		// check for timeout
		time = Sys_Milliseconds() - cl_pinglist[n].start;
		maxPing = Cvar_VariableIntegerValue( "cl_maxPing" );
		if( maxPing < 100 ) {
			maxPing = 100;
		}
		if (time < maxPing)
		{
			// not timed out yet
			time = 0;
		}
	}

	// the info only once the server answered: until then the slot holds the
	// last server's, which would name this one after it
	CL_SetServerInfoByAddress(cl_pinglist[n].adr, cl_pinglist[n].time ? cl_pinglist[n].info : NULL,
		cl_pinglist[n].time);

	*pingtime = time;
}

/*
==================
CL_GetPingInfo
==================
*/
void CL_GetPingInfo( int n, char *buf, int buflen )
{
	if (n < 0 || n >= MAX_PINGREQUESTS || !cl_pinglist[n].adr.port)
	{
		// empty or invalid slot
		if (buflen)
			buf[0] = '\0';
		return;
	}

	Q_strncpyz( buf, cl_pinglist[n].info, buflen );
}

/*
==================
CL_ClearPing
==================
*/
void CL_ClearPing( int n )
{
	if (n < 0 || n >= MAX_PINGREQUESTS)
		return;

	cl_pinglist[n].adr.port = 0;
}

/*
==================
CL_GetPingQueueCount
==================
*/
int CL_GetPingQueueCount( void )
{
	int		i;
	int		count;
	ping_t*	pingptr;

	count   = 0;
	pingptr = cl_pinglist;

	for (i=0; i<MAX_PINGREQUESTS; i++, pingptr++ ) {
		if (pingptr->adr.port) {
			count++;
		}
	}

	return (count);
}

/*
==================
CL_GetFreePing
==================
*/
ping_t* CL_GetFreePing( void )
{
	ping_t*	pingptr;
	ping_t*	best;	
	int		oldest;
	int		i;
	int		time;

	pingptr = cl_pinglist;
	for (i=0; i<MAX_PINGREQUESTS; i++, pingptr++ )
	{
		// find free ping slot
		if (pingptr->adr.port)
		{
			if (!pingptr->time)
			{
				if (Sys_Milliseconds() - pingptr->start < 500)
				{
					// still waiting for response
					continue;
				}
			}
			else if (pingptr->time < 500)
			{
				// results have not been queried
				continue;
			}
		}

		// clear it
		pingptr->adr.port = 0;
		return (pingptr);
	}

	// use oldest entry
	pingptr = cl_pinglist;
	best    = cl_pinglist;
	oldest  = INT_MIN;
	for (i=0; i<MAX_PINGREQUESTS; i++, pingptr++ )
	{
		// scan for oldest
		time = Sys_Milliseconds() - pingptr->start;
		if (time > oldest)
		{
			oldest = time;
			best   = pingptr;
		}
	}

	return (best);
}

/*
==================
CL_Ping_f
==================
*/
void CL_Ping_f( void ) {
	netadr_t	to;
	ping_t*		pingptr;
	char*		server;
	int			argc;
	netadrtype_t	family = NA_UNSPEC;

	argc = Cmd_Argc();

	if ( argc != 2 && argc != 3 ) {
		Com_Printf( "usage: ping [-4|-6] server\n");
		return;	
	}
	
	if(argc == 2)
		server = Cmd_Argv(1);
	else
	{
		if(!strcmp(Cmd_Argv(1), "-4"))
			family = NA_IP;
		else if(!strcmp(Cmd_Argv(1), "-6"))
			family = NA_IP6;
		else
			Com_Printf( "warning: only -4 or -6 as address type understood.\n");
		
		server = Cmd_Argv(2);
	}

	Com_Memset( &to, 0, sizeof(netadr_t) );

	if ( !NET_StringToAdr( server, &to, family ) ) {
		return;
	}

	pingptr = CL_GetFreePing();

	memcpy( &pingptr->adr, &to, sizeof (netadr_t) );
	pingptr->start = Sys_Milliseconds();
	pingptr->time  = 0;
	pingptr->info[0] = '\0';	// none of the slot's last server's

	CL_SetServerInfoByAddress(pingptr->adr, NULL, 0);
		
	NET_OutOfBandPrint( NS_CLIENT, to, "%s", CL_GetInfoRequest() );
}

/*
==================
CL_UpdateVisiblePings_f
==================
*/
qboolean CL_UpdateVisiblePings_f(int source) {
	int			slots, i;
	char		buff[MAX_STRING_CHARS];
	int			pingTime;
	int			max, *count;
	qboolean status = qfalse;
	serverInfo_t *server = CL_GetServerList(source, &count, &max);

	if (!server) {
		return qfalse;
	}

	cls.pingUpdateSource = source;

	slots = CL_GetPingQueueCount();
	if (slots < MAX_PINGREQUESTS) {
		max = *count;
		for (i = 0; i < max; i++) {
			if (server[i].visible) {
				if (server[i].ping == -1) {
					int j;

					if (slots >= MAX_PINGREQUESTS) {
						break;
					}
					for (j = 0; j < MAX_PINGREQUESTS; j++) {
						if (!cl_pinglist[j].adr.port) {
							continue;
						}
						if (NET_CompareAdr( cl_pinglist[j].adr, server[i].adr)) {
							// already on the list
							break;
						}
					}
					if (j >= MAX_PINGREQUESTS) {
						status = qtrue;
						for (j = 0; j < MAX_PINGREQUESTS; j++) {
							if (!cl_pinglist[j].adr.port) {
								break;
							}
						}
						memcpy(&cl_pinglist[j].adr, &server[i].adr, sizeof(netadr_t));
						cl_pinglist[j].info[0] = '\0';
						cl_pinglist[j].start = Sys_Milliseconds();
						cl_pinglist[j].time = 0;
						NET_OutOfBandPrint( NS_CLIENT, cl_pinglist[j].adr, "%s", CL_GetInfoRequest() );
						slots++;
					}
				}
				// if the server has a ping higher than cl_maxPing or
				// the ping packet got lost
				else if (server[i].ping == 0) {
					// if we are updating global servers
					if (server == cls.globalServers) {
						//
						if ( cls.numGlobalServerAddresses > 0 ) {
							// overwrite this server with one from the additional global servers
							cls.numGlobalServerAddresses--;
							CL_InitServerInfo(&server[i], &cls.globalServerAddresses[cls.numGlobalServerAddresses]);
							// NOTE: the server[i].visible flag stays untouched
						}
					}
				}
			}
		}
	} 

	if (slots) {
		status = qtrue;
	}
	for (i = 0; i < MAX_PINGREQUESTS; i++) {
		if (!cl_pinglist[i].adr.port) {
			continue;
		}
		CL_GetPing( i, buff, MAX_STRING_CHARS, &pingTime );
		if (pingTime != 0) {
			CL_ClearPing(i);
			status = qtrue;
		}
	}

	return status;
}

/*
==================
CL_ServerStatus_f
==================
*/
void CL_ServerStatus_f(void) {
	netadr_t	to, *toptr = NULL;
	char		*server;
	serverStatus_t *serverStatus;
	int			argc;
	netadrtype_t	family = NA_UNSPEC;

	argc = Cmd_Argc();

	if ( argc != 2 && argc != 3 )
	{
		if (clc.state != CA_ACTIVE || clc.demoplaying)
		{
			Com_Printf ("Not connected to a server.\n");
			Com_Printf( "usage: serverstatus [-4|-6] server\n");
			return;
		}

		toptr = &clc.serverAddress;
	}
	
	if(!toptr)
	{
		Com_Memset( &to, 0, sizeof(netadr_t) );
	
		if(argc == 2)
			server = Cmd_Argv(1);
		else
		{
			if(!strcmp(Cmd_Argv(1), "-4"))
				family = NA_IP;
			else if(!strcmp(Cmd_Argv(1), "-6"))
				family = NA_IP6;
			else
				Com_Printf( "warning: only -4 or -6 as address type understood.\n");
		
			server = Cmd_Argv(2);
		}

		toptr = &to;
		if ( !NET_StringToAdr( server, toptr, family ) )
			return;
	}

	NET_OutOfBandPrint( NS_CLIENT, *toptr, "getstatus" );

	serverStatus = CL_GetServerStatus( *toptr );
	serverStatus->address = *toptr;
	serverStatus->print = qtrue;
	serverStatus->pending = qtrue;
}

/*
==================
CL_ShowIP_f
==================
*/
void CL_ShowIP_f(void) {
	Sys_ShowIP();
}

/*
=================
CL_CDKeyValidate
=================
*/
qboolean CL_CDKeyValidate( const char *key, const char *checksum ) {
#ifdef STANDALONE
	return qtrue;
#else
	char	ch;
	byte	sum;
	char	chs[3];
	int i, len;

	len = strlen(key);
	if( len != CDKEY_LEN ) {
		return qfalse;
	}

	if( checksum && strlen( checksum ) != CDCHKSUM_LEN ) {
		return qfalse;
	}

	sum = 0;
	// for loop gets rid of conditional assignment warning
	for (i = 0; i < len; i++) {
		ch = *key++;
		switch(tolower(ch)) {
		case '2':
		case '3':
		case '7':
		case 'a':
		case 'b':
		case 'c':
		case 'd':
		case 'g':
		case 'h':
		case 'j':
		case 'l':
		case 'p':
		case 'r':
		case 's':
		case 't':
		case 'w':
			sum += ch;
			continue;
		default:
			return qfalse;
		}
	}

	sprintf(chs, "%02x", sum);
	
	if (checksum && !Q_stricmp(chs, checksum)) {
		return qtrue;
	}

	if (!checksum) {
		return qtrue;
	}

	return qfalse;
#endif
}
