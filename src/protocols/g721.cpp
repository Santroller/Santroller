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
#include "protocols/g721.hpp"
#include <stdlib.h>

static int quantize(int d, int y, const short* table, int size);
static int reconstruct(int sign, int dqln, int y);
static void update(int y, int wi, int fi, int dq, int sr, int dqsez, G721State &state);
static int predictor_zero(G721State &state);
static int predictor_pole(G721State &state);
static int step_size(G721State &state);

static const short qtab_721[7] = { -124, 80, 178, 246, 300, 349, 400 };
/*
 * Maps G.721 code word to reconstructed scale factor normalized log
 * magnitude values.
 */
static const short _dqlntab[16] = { -2048, 4,   135, 213, 273, 323, 373, 425,
                              425,   373, 323, 273, 213, 135, 4,   -2048 };

/* Maps G.721 code word to log of scale factor multiplier. */
static const short _witab[16] = { -12,  18,  41,  64,  112, 198, 355, 1122,
                            1122, 355, 198, 112, 64,  41,  18,  -12 };
/*
 * Maps G.721 code words to a set of values whose long and short
 * term averages are computed and then compared to give an indication
 * how stationary (steady state) the signal is.
 */
static const short _fitab[16] = { 0,     0,     0,     0x200, 0x200, 0x200, 0x600, 0xE00,
                            0xE00, 0x600, 0x200, 0x200, 0x200, 0,     0,     0 };

/*
 * g721_encode()
 *
 * Encodes the input value of linear PCM from sl and returns
 * the resulting code. 
 */
uint8_t g721_encode(int16_t sample, G721State &state)
{
    short sezi, se, sez; /* ACCUM */
    short d;             /* SUBTA */
    short sr;            /* ADDB */
    short y;             /* MIX */
    short dqsez;         /* ADDC */
    short dq, i;

    int sl = sample >> 2; /* linearize input sample to 14-bit PCM */

    sezi = predictor_zero(state);
    sez = sezi >> 1;
    se = (sezi + predictor_pole(state)) >> 1; /* estimated signal */

    d = sl - se; /* estimation difference */

    /* quantize the prediction difference */
    y = step_size(state);        /* quantizer step size */
    i = quantize(d, y, qtab_721, 7); /* i = ADPCM code */

    dq = reconstruct(i & 8, _dqlntab[i], y); /* quantized est diff */

    sr = (dq < 0) ? se - (dq & 0x3FFF) : se + dq; /* reconst. signal */

    dqsez = sr + sez - se; /* pole prediction diff. */

    update(y, _witab[i] << 5, _fitab[i], dq, sr, dqsez, state);

    return (i);
}

/*
 * g721_decode()
 *
 * Description:
 *
 * Decodes a 4-bit code of G.721 encoded data of i and
 * returns the resulting linear PCM
 */
int16_t g721_decode(uint8_t code, G721State &state)
{
    short sezi, sei, sez, se; /* ACCUM */
    short y;                  /* MIX */
    short sr;                 /* ADDB */
    short dq;
    short dqsez;

    int i = code & 0x0f; /* mask to get proper bits */
    sezi = predictor_zero(state);
    sez = sezi >> 1;
    sei = sezi + predictor_pole(state);
    se = sei >> 1; /* se = estimated signal */

    y = step_size(state); /* dynamic quantizer step size */

    dq = reconstruct(i & 0x08, _dqlntab[i], y); /* quantized diff. */

    sr = (dq < 0) ? (se - (dq & 0x3FFF)) : se + dq; /* reconst. signal */

    dqsez = sr - se + sez; /* pole prediction diff. */

    update(y, _witab[i] << 5, _fitab[i], dq, sr, dqsez, state);

    const int sample = sr * 4;
    return sample > INT16_MAX ? INT16_MAX : sample < INT16_MIN ? INT16_MIN : sample;
}


// quan() against the powers of two from 1 to 0x4000: how many bits a value takes, up to 15
static int quan_power2(int val)
{
    if (val <= 0)
        return 0;
    const int bits = 32 - __builtin_clz((unsigned)val);
    return bits < 15 ? bits : 15;
}

/*
 * quan()
 *
 * quantizes the input val against the table of size short integers.
 * It returns i if table[i - 1] <= val < table[i].
 *
 * Using linear search for simple coding.
 */
static int quan(int val, const short* table, int size)
{
    int i;

    for (i = 0; i < size; i++)
        if (val < *table++)
            break;
    return (i);
}

/*
 * fmult()
 *
 * returns the integer product of the 14-bit integer "an" and
 * "floating point" representation (4-bit exponent, 6-bit mantessa) "srn".
 */
static int fmult(int an, int srn)
{
    short anmag, anexp, anmant;
    short wanexp, wanmant;
    short retval;

    anmag = (an > 0) ? an : ((-an) & 0x1FFF);
    anexp = quan_power2(anmag) - 6;
    anmant = (anmag == 0) ? 32 : (anexp >= 0) ? anmag >> anexp : anmag << -anexp;
    wanexp = anexp + ((srn >> 6) & 0xF) - 13;

    wanmant = (anmant * (srn & 077) + 0x30) >> 4;
    retval = (wanexp >= 0) ? ((wanmant << wanexp) & 0x7FFF) : (wanmant >> -wanexp);

    return (((an ^ srn) < 0) ? -retval : retval);
}



/*
 * update()
 *
 * updates the state variables for each output code
 */
static void update(int y,                        /* quantizer step size */
            int wi,                       /* scale factor multiplier */
            int fi,                       /* for long/short term energies */
            int dq,                       /* quantized prediction difference */
            int sr,                       /* reconstructed signal */
            int dqsez,                    /* difference from 2-pole predictor */
            G721State &state) /* coder state pointer */
{
    int cnt;
    short mag, exp; /* Adaptive predictor, FLOAT A */
    short a2p = 0;  /* LIMC */
    short a1ul;     /* UPA1 */
    short pks1;     /* UPA2 */
    short fa1;
    char tr; /* tone/transition detector */
    short ylint, thr2, dqthr;
    short ylfrac, thr1;
    short pk0;

    pk0 = (dqsez < 0) ? 1 : 0; /* needed in updating predictor poles */

    mag = dq & 0x7FFF; /* prediction difference magnitude */
    /* TRANS */
    ylint = state.yl >> 15;           /* exponent part of yl */
    ylfrac = (state.yl >> 10) & 0x1F; /* fractional part of yl */
    thr1 = (32 + ylfrac) << ylint;         /* threshold */
    thr2 = (ylint > 9) ? 31 << 10 : thr1;  /* limit thr2 to 31 << 10 */
    dqthr = (thr2 + (thr2 >> 1)) >> 1;     /* dqthr = 0.75 * thr2 */
    if (state.td == 0)                /* signal supposed voice */
        tr = 0;
    else if (mag <= dqthr) /* supposed data, but small mag */
        tr = 0;            /* treated as voice */
    else                   /* signal is data (modem) */
        tr = 1;

    /*
     * Quantizer scale factor adaptation.
     */

    /* FUNCTW & FILTD & DELAY */
    /* update non-steady state step size multiplier */
    state.yu = y + ((wi - y) >> 5);

    /* LIMB */
    if (state.yu < 544) /* 544 <= yu <= 5120 */
        state.yu = 544;
    else if (state.yu > 5120)
        state.yu = 5120;

    /* FILTE & DELAY */
    /* update steady state step size multiplier */
    state.yl += state.yu + ((-state.yl) >> 6);

    /*
     * Adaptive predictor coefficients.
     */
    if (tr == 1) { /* reset a's and b's for modem signal */
        state.a[0] = 0;
        state.a[1] = 0;
        state.b[0] = 0;
        state.b[1] = 0;
        state.b[2] = 0;
        state.b[3] = 0;
        state.b[4] = 0;
        state.b[5] = 0;
    } else {                           /* update a's and b's */
        pks1 = pk0 ^ state.pk[0]; /* UPA2 */

        /* update predictor pole a[1] */
        a2p = state.a[1] - (state.a[1] >> 7);
        if (dqsez != 0) {
            fa1 = (pks1) ? state.a[0] : -state.a[0];
            if (fa1 < -8191) /* a2p = function of fa1 */
                a2p -= 0x100;
            else if (fa1 > 8191)
                a2p += 0xFF;
            else
                a2p += fa1 >> 5;

            if (pk0 ^ state.pk[1])
                /* LIMC */
                if (a2p <= -12160)
                    a2p = -12288;
                else if (a2p >= 12416)
                    a2p = 12288;
                else
                    a2p -= 0x80;
            else if (a2p <= -12416)
                a2p = -12288;
            else if (a2p >= 12160)
                a2p = 12288;
            else
                a2p += 0x80;
        }

        /* TRIGB & DELAY */
        state.a[1] = a2p;

        /* UPA1 */
        /* update predictor pole a[0] */
        state.a[0] -= state.a[0] >> 8;
        if (dqsez != 0) {
            if (pks1 == 0)
                state.a[0] += 192;
            else
                state.a[0] -= 192;
        }

        /* LIMD */
        a1ul = 15360 - a2p;
        if (state.a[0] < -a1ul)
            state.a[0] = -a1ul;
        else if (state.a[0] > a1ul)
            state.a[0] = a1ul;

        /* UPB : update predictor zeros b[6] */
        for (cnt = 0; cnt < 6; cnt++) {
            state.b[cnt] -= state.b[cnt] >> 8;
            if (dq & 0x7FFF) { /* XOR */
                if ((dq ^ state.dq[cnt]) >= 0)
                    state.b[cnt] += 128;
                else
                    state.b[cnt] -= 128;
            }
        }
    }

    for (cnt = 5; cnt > 0; cnt--)
        state.dq[cnt] = state.dq[cnt - 1];
    /* FLOAT A : convert dq[0] to 4-bit exp, 6-bit mantissa f.p. */
    if (mag == 0) {
        state.dq[0] = (dq >= 0) ? 0x20 : 0xFC20;
    } else {
        exp = quan_power2(mag);
        state.dq[0] = (dq >= 0) ? (exp << 6) + ((mag << 6) >> exp)
                                     : (exp << 6) + ((mag << 6) >> exp) - 0x400;
    }

    state.sr[1] = state.sr[0];
    /* FLOAT B : convert sr to 4-bit exp., 6-bit mantissa f.p. */
    if (sr == 0) {
        state.sr[0] = 0x20;
    } else if (sr > 0) {
        exp = quan_power2(sr);
        state.sr[0] = (exp << 6) + ((sr << 6) >> exp);
    } else if (sr > -32768) {
        mag = -sr;
        exp = quan_power2(mag);
        state.sr[0] = (exp << 6) + ((mag << 6) >> exp) - 0x400;
    } else
        state.sr[0] = 0xFC20;

    /* DELAY A */
    state.pk[1] = state.pk[0];
    state.pk[0] = pk0;

    /* TONE */
    if (tr == 1)           /* this sample has been treated as data */
        state.td = 0; /* next one will be treated as voice */
    else if (a2p < -11776) /* small sample-to-sample correlation */
        state.td = 1; /* signal may be data */
    else                   /* signal is voice */
        state.td = 0;

    /*
     * Adaptation speed control.
     */
    state.dms += (fi - state.dms) >> 5;          /* FILTA */
    state.dml += (((fi << 2) - state.dml) >> 7); /* FILTB */

    if (tr == 1)
        state.ap = 256;
    else if (y < 1536) /* SUBTC */
        state.ap += (0x200 - state.ap) >> 4;
    else if (state.td == 1)
        state.ap += (0x200 - state.ap) >> 4;
    else if (abs((state.dms << 2) - state.dml) >= (state.dml >> 3))
        state.ap += (0x200 - state.ap) >> 4;
    else
        state.ap += (-state.ap) >> 4;
}


/*
 * g72x_init_state()
 *
 * This routine initializes and/or resets the g72x_state structure
 * pointed to by 'state'.
 * All the initial state values are specified in the CCITT G.721 document.
 */
void G721State::reset()
{
    yl = 34816;
    yu = 544;
    dms = dml = ap = 0;
    td = false;
    for (int i = 0; i < 2; i++)
    {
        a[i] = pk[i] = 0;
        sr[i] = 32;
    }
    for (int i = 0; i < 6; i++)
    {
        b[i] = 0;
        dq[i] = 32;
    }
}

/*
 * predictor_zero()
 *
 * computes the estimated signal from 6-zero predictor.
 *
 */
static int predictor_zero(G721State &state)
{
    int i;
    int sezi;

    sezi = fmult(state.b[0] >> 2, state.dq[0]);
    for (i = 1; i < 6; i++) /* ACCUM */
        sezi += fmult(state.b[i] >> 2, state.dq[i]);
    return (sezi);
}
/*
 * predictor_pole()
 *
 * computes the estimated signal from 2-pole predictor.
 *
 */
static int predictor_pole(G721State &state)
{
    return (fmult(state.a[1] >> 2, state.sr[1]) +
            fmult(state.a[0] >> 2, state.sr[0]));
}
/*
 * step_size()
 *
 * computes the quantization step size of the adaptive quantizer.
 *
 */
static int step_size(G721State &state)
{
    int y;
    int dif;
    int al;

    if (state.ap >= 256)
        return (state.yu);
    else {
        y = state.yl >> 6;
        dif = state.yu - y;
        al = state.ap >> 2;
        if (dif > 0)
            y += (dif * al) >> 6;
        else if (dif < 0)
            y += (dif * al + 0x3F) >> 6;
        return (y);
    }
}

/*
 * quantize()
 *
 * Given a raw sample, 'd', of the difference signal and a
 * quantization step size scale factor, 'y', this routine returns the
 * ADPCM codeword to which that sample gets quantized.  The step
 * size scale factor division operation is done in the log base 2 domain
 * as a subtraction.
 */
static int quantize(int d,        /* Raw difference signal sample */
             int y,        /* Step size multiplier */
             const short* table, /* quantization table */
             int size)     /* table size of short integers */
{
    short dqm;  /* Magnitude of 'd' */
    short exp;  /* Integer part of base 2 log of 'd' */
    short mant; /* Fractional part of base 2 log */
    short dl;   /* Log of magnitude of 'd' */
    short dln;  /* Step size scale factor normalized log */
    int i;

    /*
     * LOG
     *
     * Compute base 2 log of 'd', and store in 'dl'.
     */
    dqm = abs(d);
    exp = quan_power2(dqm >> 1);
    mant = ((dqm << 7) >> exp) & 0x7F; /* Fractional portion. */
    dl = (exp << 7) + mant;

    /*
     * SUBTB
     *
     * "Divide" by step size multiplier.
     */
    dln = dl - (y >> 2);

    /*
     * QUAN
     *
     * Obtain codword i for 'd'.
     */
    i = quan(dln, table, size);
    if (d < 0) /* take 1's complement of i */
        return ((size << 1) + 1 - i);
    else if (i == 0)              /* take 1's complement of 0 */
        return ((size << 1) + 1); /* new in 1988 */
    else
        return (i);
}
/*
 * reconstruct()
 *
 * Returns reconstructed difference signal 'dq' obtained from
 * codeword 'i' and quantization step size scale factor 'y'.
 * Multiplication is performed in log base 2 domain as addition.
 */
static int reconstruct(int sign, /* 0 for non-negative value */
                int dqln, /* G.72x codeword */
                int y)    /* Step size multiplier */
{
    short dql; /* Log of 'dq' magnitude */
    short dex; /* Integer part of log */
    short dqt;
    short dq; /* Reconstructed difference signal sample */

    dql = dqln + (y >> 2); /* ADDA */

    if (dql < 0) {
        return ((sign) ? -0x8000 : 0);
    } else { /* ANTILOG */
        dex = (dql >> 7) & 15;
        dqt = 128 + (dql & 127);
        dq = (dqt << 7) >> (14 - dex);
        return ((sign) ? (dq - 0x8000) : dq);
    }
}