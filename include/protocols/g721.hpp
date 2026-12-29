/*
 * This source code is a product of Sun Microsystems, Inc. and is provided
 * for unrestricted use.  Users may copy or modify this source code without
 * charge.
 *
 * SUN SOURCE CODE IS PROVIDED AS IS WITH NO WARRANTIES OF ANY KIND INCLUDING
 * THE WARRANTIES OF DESIGN, MERCHANTIBILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE, OR ARISING FROM A COURSE OF DEALING, USAGE OR TRADE PRACTICE.
 *
 * Sun source code is provided with no support and without any obligation on
 * the part of Sun Microsystems, Inc. to assist in its use, correction,
 * modification or enhancement.
 *
 * SUN MICROSYSTEMS, INC. SHALL HAVE NO LIABILITY WITH RESPECT TO THE
 * INFRINGEMENT OF COPYRIGHTS, TRADE SECRETS OR ANY PATENTS BY THIS SOFTWARE
 * OR ANY PART THEREOF.
 *
 * In no event will Sun Microsystems, Inc. be liable for any lost revenue
 * or profits or other special, indirect and consequential damages, even if
 * Sun has been advised of the possibility of such damages.
 *
 * Sun Microsystems, Inc.
 * 2550 Garcia Avenue
 * Mountain View, California  94043
 */
#pragma once
#include <stdint.h>

// CCITT G.721 (32 kbit/s G.726) ADPCM, which Xbox 360 portals take their speaker's audio as. Sun's reference
// implementation, cut down to the one bit rate and with power of two lookups done by counting bits.
struct G721State
{
    int32_t yl; // Locked or steady state step size multiplier
    int16_t yu; // Unlocked or non-steady state step size multiplier
    int16_t dms; // Short term energy estimate
    int16_t dml; // Long term energy estimate
    int16_t ap; // Linear weighting coefficient of yl and yu
    int16_t a[2]; // Coefficients of the pole portion of the prediction filter
    int16_t b[6]; // Coefficients of the zero portion of the prediction filter
    int16_t pk[2]; // Signs of the previous two samples of a partially reconstructed signal
    int16_t dq[6]; // Previous 6 samples of the quantized difference signal, in an internal floating point format
    int16_t sr[2]; // Previous 2 samples of the reconstructed signal, in the same format
    bool td; // Delayed tone detect

    G721State() { reset(); }
    void reset();
};

// A 16 bit sample to a 4 bit code, and back
uint8_t g721_encode(int16_t sample, G721State &state);
int16_t g721_decode(uint8_t code, G721State &state);
