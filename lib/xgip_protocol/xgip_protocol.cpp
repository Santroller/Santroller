/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2024 OpenStickCommunity (gp2040-ce.info)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 */

#include "xgip_protocol.h"
#include <string.h>
#include <stdio.h>

// Default Constructor
XGIPProtocol::XGIPProtocol()
{
    reset();
}

// Default Destructor
XGIPProtocol::~XGIPProtocol()
{
}

void XGIPProtocol::copyAttributes(XGIPProtocol* packet)
{
    reset();
    header = packet->header;
    setData(packet->getData(), packet->getDataLength());
}

// Reset packet information
void XGIPProtocol::reset()
{
    memset((void *)&header, 0, sizeof(GipHeader_t));
    actualDataReceived = 0; // How much actual data have we received?
    totalDataSent = 0;      // How much actual data have we sent?
    numberOfChunksSent = 0; // How many actual chunks have we sent?
    chunkEnded = false;     // Are we at the end of the chunk?
    isValidPacket = false;  // Is this a valid packet?
    memset(data, 0, 1024);
    dataLength = 0;                    // Set data length to 0
    memset(packet, 0, sizeof(packet)); // Set our packet to 0
    packetLength = 0;                  // Set packet length to 0
    parsedWireLength = 0;              // Set parsed wire length to 0
    lastChunkLength = 0;
    gapAcked = false;
    isWaitingToSend = false;
}

// Parse incoming packet
bool XGIPProtocol::parse(const uint8_t *buffer, uint16_t len)
{
    // Do we have enough room for a header? No, this isn't valid
    if (len < 4)
    {
        reset();
        isValidPacket = false;
        parsedWireLength = 0;
        return false;
    }

    // Set packet length
    packetLength = len;
    parsedWireLength = 0;

    // Use buffer as a raw packet without copying to our internal structure
    GipHeader_t *newPacket = (GipHeader_t *)buffer;
    if (newPacket->command == GIP_ACK_RESPONSE)
    {
        if (len < 13 || newPacket->internal != 0x01 || newPacket->length != 0x09)
        {
            reset();
            isValidPacket = false;
            return false; // something malformed in this packet
        }
        memcpy((void *)&header, buffer, sizeof(GipHeader_t));
        isValidPacket = true; // don't do anything with ack packets for now
        parsedWireLength = 13;
        return true;
    }
    else
    { // Non-ACK
        // Continue parsing chunked data
        if (newPacket->chunked == true)
        {
            memcpy((void *)&header, buffer, sizeof(GipHeader_t)); // Always copy to header buffer
            uint16_t packet_len;
            uint16_t total_len_or_offset;
            const uint8_t *packet = buffer + offsetof(GipHeader_t, length);
            const uint8_t *end = buffer + len;
            uint8_t read = readLeb128(packet, end, &packet_len);
            if (read == 0)
            {
                isValidPacket = false;
                return false;
            }
            packet += read;
            read = readLeb128(packet, end, &total_len_or_offset);
            if (read == 0)
            {
                isValidPacket = false;
                return false;
            }
            packet += read;
            if (packet_len == 0)
            { // END OF CHUNK
                // Ending with a fragment still missing: ACK what arrived in order, so the sender resends
                // the rest ([MS-GIPUSB] 3.1.5.1)
                if (actualDataReceived < total_len_or_offset && total_len_or_offset <= dataLength)
                {
                    header.needsAck = 1;
                    isValidPacket = true;
                    parsedWireLength = (uint16_t)(packet - buffer);
                    return true;
                }
                // Verify chunk is good. The first fragment's size can be an upper bound: Glam drums
                // announce 825 bytes for a 285 byte reply, and then end at 285
                if (dataLength != total_len_or_offset && total_len_or_offset < dataLength &&
                    actualDataReceived == total_len_or_offset)
                {
                    dataLength = total_len_or_offset;
                }
                if (dataLength != total_len_or_offset)
                {
                    printf("xgip chunk fail end mismatch len=%d total=%d recvd=%d\n",
                           dataLength, total_len_or_offset, actualDataReceived);
                    isValidPacket = false;
                    return false;
                }
                chunkEnded = true;
                isValidPacket = true;
                parsedWireLength = (uint16_t)(packet - buffer);
                return true; // we're good!
            }
            uint16_t chunk_offset = 0;
            if (header.chunkStart == 1)
            { // START OF CHUNK
                reset();
                memcpy((void *)&header, buffer, sizeof(GipHeader_t));
                dataLength = total_len_or_offset;
                chunk_offset = 0;
            }
            else
            {
                chunk_offset = total_len_or_offset;
            }

            if (chunk_offset + packet_len > sizeof(data) || packet + packet_len > buffer + len)
            {
                printf("xgip chunk fail bounds off=%d len=%d avail=%ld max=%ld\n",
                       chunk_offset, packet_len, (long)(buffer + len - packet), (long)sizeof(data));
                isValidPacket = false;
                return false;
            }
            parsedWireLength = (uint16_t)((packet - buffer) + packet_len);
            // Only data that follows on from what arrived in order is kept. A fragment past a gap (one
            // got lost) is dropped, and the ACK says how far the data runs unbroken, so the sender goes
            // back and resends from there ([MS-GIPUSB] 3.1.5.1). Keeping it would leave a hole in the
            // message, and the ACK would tell the sender it all arrived
            if (chunk_offset > actualDataReceived)
            {
                // Once per gap, rather than for every fragment the sender has already sent past it
                if (!gapAcked)
                {
                    header.needsAck = 1;
                    gapAcked = true;
                }
                isValidPacket = true;
                return true;
            }
            gapAcked = false;
            memcpy(&data[chunk_offset], packet, packet_len);
            lastChunkLength = chunk_offset + packet_len;
            if (lastChunkLength > actualDataReceived)
            {
                actualDataReceived = lastChunkLength;
            }
            if (actualDataReceived == dataLength)
            {
                header.needsAck = 1;
            }
            numberOfChunksSent++; // count our chunks for the ACK
            isValidPacket = true;
            return true;  // Successfully processed chunk
        }
        else
        {
            reset();
            memcpy((void *)&header, buffer, sizeof(GipHeader_t));
            if (header.length > 0)
            {
                if (sizeof(GipHeader_t) + header.length > len)
                {
                    reset();
                    isValidPacket = false;
                    return false;
                }
                memcpy(data, &buffer[4], header.length); // copy incoming data
            }
            actualDataReceived = header.length;
            dataLength = actualDataReceived;
            packetLength = sizeof(GipHeader_t) + header.length;
            parsedWireLength = packetLength;
            isValidPacket = true;
            return true;
        }
    }

    return false;
}

bool XGIPProtocol::endOfChunk()
{
    return chunkEnded;
}

bool XGIPProtocol::validate()
{ // is valid packet?
    return isValidPacket;
}

void XGIPProtocol::incrementSequence()
{
    header.sequence++;
    if (header.sequence == 0)
        header.sequence = 1;
}

void XGIPProtocol::setSequence(uint8_t seq)
{
    header.sequence = seq;
}

void XGIPProtocol::setAttributes(uint8_t cmd, uint8_t seq, uint8_t internal, uint8_t isChunked, uint8_t needsAck)
{ // Set attributes for next output packet
    header.command = cmd;
    header.sequence = seq;
    header.internal = internal;
    header.chunked = isChunked;
    header.needsAck = needsAck;
}

bool XGIPProtocol::setData(const uint8_t *buffer, uint16_t len)
{
    if (len > sizeof(data))
    {
        return false;
    }
    memcpy(data, buffer, len);
    dataLength = len;
    return true;
}

// Returns the number of bytes read, or 0 if the field runs past end or is longer than the
// 4 bytes [MS-GIPUSB] 2.2.10.4 allows
uint8_t XGIPProtocol::readLeb128(const uint8_t *data, const uint8_t *end, uint16_t *out)
{
    uint8_t read = 0;
    uint32_t result = 0;
    unsigned char byte;
    do
    {
        if (data >= end || read == 4)
        {
            return 0;
        }
        byte = *data++;
        result |= (uint32_t)(byte & 0x7f) << (7 * read); /* low-order 7 bits of byte */
        read++;
    } while ((byte & 0x80) != 0);
    *out = (uint16_t)result;
    return read;
}

uint16_t XGIPProtocol::writeLeb128(uint8_t *dest, uint16_t len, bool pad)
{
    if (pad)
    {
        // if < 128, length is put in the second byte
        if (len < 0x80)
        {
            dest[0] = 0x80 | len;
            dest[1] = 0;
            return 2;
        }
    }
    uint16_t temp = 0;
    do
    {
        uint8_t byte = len & 0x7f; /* low-order 7 bits of value */
        len >>= 7;
        if (len != 0)     /* more bytes to come */
            byte |= 0x80; /* set high-order bit of byte */
        *dest++ = byte;
        temp++;
    } while (len != 0);
    return temp;
}
// Generate XGIP Packet for output
uint8_t *XGIPProtocol::generatePacket()
{
    if (header.chunked == 1 && numberOfChunksSent == 0 && dataLength < GIP_MAX_CHUNK_SIZE)
    {
        // In the rare case the chunked packet is < max chunk size it fits in a single
        // packet: send it unfragmented, BUT we still require an ACK and have to reply to it
        header.chunkStart = 0;
        header.chunked = 0;
        header.needsAck = 1;
    }
    if (header.chunked == 0)
    { // Simple data packet does not require chunk logic
        header.length = (uint8_t)dataLength;
        memcpy(packet, &header, sizeof(GipHeader_t));
        memcpy((void *)&packet[4], data, dataLength);
        packetLength = sizeof(GipHeader_t) + dataLength;
        isWaitingToSend = false;
    }
    else
    { // Are we a chunk?
        if (numberOfChunksSent > 0 && totalDataSent == dataLength)
        { // General Final Chunk Packet (End-Packet)
            header.needsAck = 0;
            header.length = 0;
            memcpy(packet, &header, sizeof(GipHeader_t));
            packetLength = sizeof(GipHeader_t) + writeLeb128(packet + sizeof(GipHeader_t), dataLength, true);
            chunkEnded = true;
            isWaitingToSend = false;
        }
        else
        {
            if (numberOfChunksSent == 0)
            {
                header.chunkStart = 1;
            }
            else
            {
                header.chunkStart = 0; // set chunk start to 0 in all other cases
            }

            // Ack on 1st and every 5th interval
            //    Note: this will send on (0 chunks sent) 1st, (4 chunks sent) 5th, (5 chunks sent) 10th, (5 chunks sent) 15th. this is correct
            if (numberOfChunksSent == 0 || (numberOfChunksSent + 1) % 5 == 0)
            {
                header.needsAck = 1;
            }
            else
            {
                header.needsAck = 0;
            }

            // Assume we're sending the maximum chunk size
            uint16_t dataToSend = GIP_MAX_CHUNK_SIZE;
            bool end = false;

            // If we're at the end, reduce data to send and set the ack flag
            if ((dataLength - totalDataSent) < dataToSend)
            {
                dataToSend = dataLength - totalDataSent;
                header.needsAck = 1;
                end = true;
            }

            uint8_t *lebPacket = packet + offsetof(GipHeader_t, length);
            // Copy our header and data to the packet
            memcpy(packet, &header, sizeof(GipHeader_t));
            if (numberOfChunksSent == 0)
            {
                lebPacket += writeLeb128(lebPacket, dataToSend, dataLength < 0x80);
                lebPacket += writeLeb128(lebPacket, dataLength, false);
            }
            else if (end)
            {
                // Downstream headers must be an even length: the last fragment pads the
                // offset field instead of the length ([MS-GIPUSB] 3.1.5.2, Table 25)
                lebPacket += writeLeb128(lebPacket, dataToSend, false);
                lebPacket += writeLeb128(lebPacket, totalDataSent, totalDataSent < 0x80);
            }
            else
            {
                lebPacket += writeLeb128(lebPacket, dataToSend, totalDataSent < 0x80);
                lebPacket += writeLeb128(lebPacket, totalDataSent, false);
            }
            memcpy(lebPacket, &data[totalDataSent], dataToSend);
            packetLength = lebPacket - packet + dataToSend;
            totalDataSent += dataToSend; // Total Data Sent in bytes
            numberOfChunksSent++;        // Number of Chunks sent so far
            // More chunks are pending: if this was the last data chunk, the
            // final end-of-chunk marker packet still needs to be generated/sent
            isWaitingToSend = true;
        }
    }
    return packet;
}

uint8_t *XGIPProtocol::generateAckPacket()
{ // Generate output packet
    // Both carry the client id, for devices plugged into the controller
    packet[0] = 0x01;
    packet[1] = 0x20 | header.client;
    packet[2] = header.sequence;
    packet[3] = 0x09;
    packet[4] = 0x00;
    packet[5] = header.command;
    packet[6] = 0x20 | header.client;

    // How much of the message has arrived in order, which for a fragmented one is where the sender
    // carries on from ([MS-GIPUSB] 3.1.5.1)
    uint16_t dataReceived = actualDataReceived;
    packet[7] = dataReceived & 0x00FF;
    packet[8] = (dataReceived & 0xFF00) >> 8;
    packet[9] = 0x00;
    packet[10] = 0x00;
    if (header.chunked == true)
    { // Are we a chunk?
        uint16_t left = (dataLength >= dataReceived) ? (dataLength - dataReceived) : 0;
        packet[11] = left & 0x00FF;
        packet[12] = (left & 0xFF00) >> 8;
    }
    else
    {
        packet[11] = 0;
        packet[12] = 0;
    }
    packetLength = 13;
    return packet;
}

// Get last generated output packet length
uint16_t XGIPProtocol::getPacketLength()
{
    return packetLength;
}

// Get wire length of last parsed incoming packet
uint16_t XGIPProtocol::getParsedWireLength() const
{
    return parsedWireLength;
}

// Get the header information if the packet needs an ACK
uint8_t XGIPProtocol::getPacketAck()
{
    return header.needsAck;
}

// Get command of a parsed packet
uint8_t XGIPProtocol::getCommand()
{
    return header.command;
}

// Is this packet chunked?
uint8_t XGIPProtocol::getChunked()
{
    return header.chunked;
}

// Get seqeuence in the header
uint8_t XGIPProtocol::getSequence()
{
    return header.sequence;
}

// Get data from a packet or packet-chunk
uint8_t *XGIPProtocol::getData()
{
    return data;
}

// Get length of a packet or packet-chunk
uint16_t XGIPProtocol::getDataLength()
{
    return dataLength;
}

// Get chunk data from incoming packet
bool XGIPProtocol::getChunkData(XGIPProtocol &packet)
{
    return false;
}

// Last packet parsed needs an ACK
bool XGIPProtocol::ackRequired()
{
    return header.needsAck;
}

bool XGIPProtocol::waitingToSend()
{
    return isWaitingToSend;
}