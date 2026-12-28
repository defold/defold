// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#include "sslsocket.h"
#include "atomic.h"
#include "time.h"

#include <errno.h>
#include <float.h>
#include <stdlib.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CFNetwork/CFNetwork.h>
#include <Foundation/Foundation.h>
#include <Security/Security.h>

namespace
{
    CFArrayRef g_TrustedCertificates = 0;

    static void ClearTrustedCertificates()
    {
        if (g_TrustedCertificates != 0)
        {
            CFRelease(g_TrustedCertificates);
            g_TrustedCertificates = 0;
        }
    }

    static SecCertificateRef CreateCertificateFromData(NSData* data)
    {
        if (data == nil || [data length] == 0)
        {
            return 0;
        }
        return SecCertificateCreateWithData(kCFAllocatorDefault, (CFDataRef)data);
    }

    static bool AddPEMCertificates(CFMutableArrayRef certificates, NSString* text)
    {
        static NSString* begin_marker = @"-----BEGIN CERTIFICATE-----";
        static NSString* end_marker = @"-----END CERTIFICATE-----";

        bool added = false;
        NSRange search_range = NSMakeRange(0, [text length]);
        while (search_range.location < [text length])
        {
            NSRange begin_range = [text rangeOfString:begin_marker options:0 range:search_range];
            if (begin_range.location == NSNotFound)
            {
                break;
            }

            NSUInteger content_start = begin_range.location + begin_range.length;
            NSRange end_search_range = NSMakeRange(content_start, [text length] - content_start);
            NSRange end_range = [text rangeOfString:end_marker options:0 range:end_search_range];
            if (end_range.location == NSNotFound)
            {
                break;
            }

            NSString* base64 = [text substringWithRange:NSMakeRange(content_start, end_range.location - content_start)];
            NSArray* parts = [base64 componentsSeparatedByCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
            NSString* compact_base64 = [parts componentsJoinedByString:@""];
            NSData* der = [[[NSData alloc] initWithBase64EncodedString:compact_base64 options:NSDataBase64DecodingIgnoreUnknownCharacters] autorelease];
            SecCertificateRef certificate = CreateCertificateFromData(der);
            if (certificate != 0)
            {
                CFArrayAppendValue(certificates, certificate);
                CFRelease(certificate);
                added = true;
            }

            NSUInteger next_location = end_range.location + end_range.length;
            search_range = NSMakeRange(next_location, [text length] - next_location);
        }

        return added;
    }

    static CFArrayRef CreateCertificatesFromBuffer(const uint8_t* key, uint32_t keylen)
    {
        @autoreleasepool
        {
            CFMutableArrayRef certificates = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
            if (certificates == 0)
            {
                return 0;
            }

            NSString* text = [[[NSString alloc] initWithBytes:key length:keylen encoding:NSASCIIStringEncoding] autorelease];
            if (text != nil)
            {
                AddPEMCertificates(certificates, text);
            }

            if (CFArrayGetCount(certificates) == 0)
            {
                NSData* der = [NSData dataWithBytes:key length:keylen];
                SecCertificateRef certificate = CreateCertificateFromData(der);
                if (certificate != 0)
                {
                    CFArrayAppendValue(certificates, certificate);
                    CFRelease(certificate);
                }
            }

            if (CFArrayGetCount(certificates) == 0)
            {
                CFRelease(certificates);
                return 0;
            }

            return certificates;
        }
    }

    static bool ValidatePeerCertificateChain(CFReadStreamRef read_stream)
    {
        SecTrustRef trust = (SecTrustRef)CFReadStreamCopyProperty(read_stream, kCFStreamPropertySSLPeerTrust);
        if (trust == 0)
        {
            return false;
        }

        OSStatus status = SecTrustSetAnchorCertificates(trust, g_TrustedCertificates);
        if (status == errSecSuccess)
        {
            status = SecTrustSetAnchorCertificatesOnly(trust, true);
        }

        bool trusted = status == errSecSuccess && SecTrustEvaluateWithError(trust, 0);
        CFRelease(trust);
        return trusted;
    }
}

namespace dmSSLSocket
{
    struct SSLSocket
    {
        dmSocket::Socket m_Socket;
        CFReadStreamRef  m_ReadStream;
        CFWriteStreamRef m_WriteStream;
        CFRunLoopRef     m_RunLoop;
    };

    static void ScheduleStreams(CFReadStreamRef read_stream, CFWriteStreamRef write_stream, CFRunLoopRef run_loop, CFRunLoopMode mode)
    {
        CFReadStreamScheduleWithRunLoop(read_stream, run_loop, mode);
        CFWriteStreamScheduleWithRunLoop(write_stream, run_loop, mode);
    }

    static void UnscheduleStreams(CFReadStreamRef read_stream, CFWriteStreamRef write_stream, CFRunLoopRef run_loop, CFRunLoopMode mode)
    {
        CFReadStreamUnscheduleFromRunLoop(read_stream, run_loop, mode);
        CFWriteStreamUnscheduleFromRunLoop(write_stream, run_loop, mode);
    }

    static void EnsureStreamsScheduledOnCurrentRunLoop(Socket socket)
    {
        // HTTP connections can be pooled across worker threads. Keep CFStream
        // readiness updates attached to the run loop of the thread doing I/O.
        CFRunLoopRef run_loop = CFRunLoopGetCurrent();
        if (socket->m_RunLoop == run_loop)
        {
            return;
        }

        if (socket->m_RunLoop != 0)
        {
            UnscheduleStreams(socket->m_ReadStream, socket->m_WriteStream, socket->m_RunLoop, kCFRunLoopDefaultMode);
            CFRelease(socket->m_RunLoop);
        }

        CFRetain(run_loop);
        ScheduleStreams(socket->m_ReadStream, socket->m_WriteStream, run_loop, kCFRunLoopDefaultMode);
        socket->m_RunLoop = run_loop;
    }

    static dmSocket::Result StreamErrorToSocketResult(CFStreamError error)
    {
        if (error.domain == kCFStreamErrorDomainPOSIX)
        {
            switch (error.error)
            {
                case EAGAIN:
#if EWOULDBLOCK != EAGAIN
                case EWOULDBLOCK:
#endif
                case ETIMEDOUT:
                    return dmSocket::RESULT_WOULDBLOCK;
                case ECONNRESET:
                    return dmSocket::RESULT_CONNRESET;
                case EPIPE:
                    return dmSocket::RESULT_PIPE;
                default:
                    break;
            }
        }
        else if (error.domain == kCFStreamErrorDomainSSL)
        {
            switch (error.error)
            {
                case errSSLWouldBlock:
                    return dmSocket::RESULT_WOULDBLOCK;
                case errSSLClosedAbort:
                case errSSLClosedNoNotify:
                case errSSLClosedGraceful:
                    return dmSocket::RESULT_CONNRESET;
                default:
                    break;
            }
        }
        return dmSocket::RESULT_UNKNOWN;
    }

    static Result StreamErrorToSSLResult(CFStreamError error)
    {
        dmSocket::Result socket_result = StreamErrorToSocketResult(error);
        if (socket_result == dmSocket::RESULT_WOULDBLOCK)
        {
            return RESULT_WOULDBLOCK;
        }
        if (socket_result == dmSocket::RESULT_CONNRESET || socket_result == dmSocket::RESULT_PIPE)
        {
            return RESULT_CONNREFUSED;
        }
        return RESULT_HANDSHAKE_FAILED;
    }

    // Opening the streams starts an asynchronous TLS handshake. The handshake
    // can still be in progress when this function returns RESULT_OK.
    static Result OpenStreams(CFReadStreamRef read_stream, CFWriteStreamRef write_stream)
    {
        if (!CFReadStreamOpen(read_stream))
        {
            return StreamErrorToSSLResult(CFReadStreamGetError(read_stream));
        }

        if (!CFWriteStreamOpen(write_stream))
        {
            return StreamErrorToSSLResult(CFWriteStreamGetError(write_stream));
        }

        return RESULT_OK;
    }

    // The read and write callbacks differ only in the stream parameter type.
    // Both record events for OpenVerifiedStreams and stop its nested run loop.
    template <typename Stream>
    static void OnHandshakeEvent(Stream, CFStreamEventType event, void* context)
    {
        *(CFOptionFlags*)context |= event;
        CFRunLoopStop(CFRunLoopGetCurrent());
    }

    /**
     * Run the current thread's event loop while waiting for a TLS handshake event.
     * @param mode [type:CFRunLoopMode] Run loop mode in which both streams are scheduled.
     * @param deadline [type:uint64_t] Absolute deadline in microseconds on the dmTime::GetMonotonicTime()
     *     clock, or 0 for an unlimited wait.
     * @param cancelflag [type:int*] Optional request flag read atomically. A nonzero value cancels
     *     the wait. Pass 0 to disable cancellation.
     * @param events [type:const CFOptionFlags*] Stream event flags set by OnHandshakeEvent.
     * @return RESULT_WOULDBLOCK on timeout or cancellation, or RESULT_OK when a stream event
     *     arrives or the run loop stops or finishes. The caller must check the events and peer trust.
     */
    static Result WaitForHandshake(CFRunLoopMode mode, uint64_t deadline, int* cancelflag, const CFOptionFlags* events)
    {
        // Setting the request's cancellation flag does not wake CFRunLoop.
        // Limit each wait only for callers that support cancellation.
        const CFTimeInterval cancel_interval = 0.05;
        while (!cancelflag || !dmAtomicGet32(cancelflag))
        {
            CFTimeInterval seconds = DBL_MAX;
            if (deadline)
            {
                uint64_t now = dmTime::GetMonotonicTime();
                if (now >= deadline)
                {
                    return RESULT_WOULDBLOCK;
                }

                seconds = (deadline - now) / 1000000.0;
            }

            if (cancelflag && seconds > cancel_interval)
            {
                seconds = cancel_interval;
            }

            // CFRunLoop can report a poll timeout even when the callback stopped it.
            // A ready stream may never signal again until we send the request.
            if (CFRunLoopRunInMode(mode, seconds, false) != kCFRunLoopRunTimedOut || *events)
            {
                return RESULT_OK;
            }
        }

        return RESULT_WOULDBLOCK;
    }

    /**
     * Open both streams and wait for the first read or write readiness event before
     * evaluating peer trust against the configured certificates (Apple TN2232).
     * @param read_stream [type:CFReadStreamRef] TLS input stream used to obtain peer trust.
     * @param write_stream [type:CFWriteStreamRef] TLS output stream paired with the input stream.
     * @param deadline [type:uint64_t] Absolute deadline in microseconds on the dmTime::GetMonotonicTime()
     *     clock, including stream setup and trust evaluation, or 0 for no timeout.
     * @param cancelflag [type:int*] Optional request flag read atomically. A nonzero value cancels
     *     the handshake. Pass 0 to disable cancellation.
     * @return RESULT_OK if the peer is trusted, RESULT_SSL_INIT_FAILED if callback registration
     *     fails, RESULT_WOULDBLOCK on timeout, cancellation or a would-block error,
     *     RESULT_CONNREFUSED if the connection closes or resets, or RESULT_HANDSHAKE_FAILED
     *     if trust verification fails or another stream error occurs.
     */
    static Result OpenVerifiedStreams(CFReadStreamRef read_stream, CFWriteStreamRef write_stream, uint64_t deadline, int* cancelflag)
    {
        // Register before opening so we catch the first event. Errors and EOF
        // must also wake the caller when the socket has no timeout.
        CFOptionFlags events = 0;
        CFStreamClientContext context = { 0, &events, 0, 0, 0 };
        CFOptionFlags errors = kCFStreamEventErrorOccurred | kCFStreamEventEndEncountered;
        Result result = RESULT_SSL_INIT_FAILED;
        if (CFReadStreamSetClient(read_stream, errors | kCFStreamEventHasBytesAvailable, OnHandshakeEvent, &context) &&
            CFWriteStreamSetClient(write_stream, errors | kCFStreamEventCanAcceptBytes, OnHandshakeEvent, &context))
        {
            // A private mode keeps the wait from dispatching unrelated callbacks
            // on the calling thread.
            CFRunLoopRef run_loop = CFRunLoopGetCurrent();
            CFRunLoopMode mode = CFSTR("dmSSLSocketHandshake");
            ScheduleStreams(read_stream, write_stream, run_loop, mode);

            result = OpenStreams(read_stream, write_stream);
            if (result == RESULT_OK)
            {
                result = WaitForHandshake(mode, deadline, cancelflag, &events);
            }

            UnscheduleStreams(read_stream, write_stream, run_loop, mode);
        }

        // Both callbacks borrow the stack variable 'events'. Detach them before
        // returning, even if only one callback was registered successfully.
        CFReadStreamSetClient(read_stream, kCFStreamEventNone, 0, 0);
        CFWriteStreamSetClient(write_stream, kCFStreamEventNone, 0, 0);

        if (result != RESULT_OK)
        {
            return result;
        }

        if (events & kCFStreamEventErrorOccurred)
        {
            CFStreamError error = CFReadStreamGetStatus(read_stream) == kCFStreamStatusError
                                ? CFReadStreamGetError(read_stream)
                                : CFWriteStreamGetError(write_stream);
            return StreamErrorToSSLResult(error);
        }

        if (events & kCFStreamEventEndEncountered)
        {
            return RESULT_CONNREFUSED;
        }

        // Trust evaluation is synchronous and can consume the rest of the timeout.
        bool trusted = events && ValidatePeerCertificateChain(read_stream);
        if ((deadline && dmTime::GetMonotonicTime() >= deadline) || (cancelflag && dmAtomicGet32(cancelflag)))
        {
            return RESULT_WOULDBLOCK;
        }

        return trusted ? RESULT_OK : RESULT_HANDSHAKE_FAILED;
    }

    static dmSocket::Result ReadStreamNotReadyResult(CFReadStreamRef read_stream)
    {
        CFStreamStatus status = CFReadStreamGetStatus(read_stream);
        if (status == kCFStreamStatusError)
        {
            return StreamErrorToSocketResult(CFReadStreamGetError(read_stream));
        }
        if (status == kCFStreamStatusAtEnd || status == kCFStreamStatusClosed)
        {
            return dmSocket::RESULT_CONNRESET;
        }
        return dmSocket::RESULT_WOULDBLOCK;
    }

    static dmSocket::Result WriteStreamNotReadyResult(CFWriteStreamRef write_stream)
    {
        CFStreamStatus status = CFWriteStreamGetStatus(write_stream);
        if (status == kCFStreamStatusError)
        {
            return StreamErrorToSocketResult(CFWriteStreamGetError(write_stream));
        }
        if (status == kCFStreamStatusAtEnd || status == kCFStreamStatusClosed)
        {
            return dmSocket::RESULT_CONNRESET;
        }
        return dmSocket::RESULT_WOULDBLOCK;
    }

    static bool SetStreamProperty(CFReadStreamRef read_stream, CFWriteStreamRef write_stream, CFStringRef property, CFTypeRef value)
    {
        return CFReadStreamSetProperty(read_stream, property, value) && CFWriteStreamSetProperty(write_stream, property, value);
    }

    Result Initialize()
    {
        return RESULT_OK;
    }

    Result Finalize()
    {
        ClearTrustedCertificates();
        return RESULT_OK;
    }

    Result SetSslPublicKeys(const uint8_t* key, uint32_t keylen)
    {
        ClearTrustedCertificates();

        g_TrustedCertificates = CreateCertificatesFromBuffer(key, keylen);
        if (g_TrustedCertificates == 0)
        {
            return RESULT_SSL_INIT_FAILED;
        }

        return RESULT_OK;
    }

    Result New(dmSocket::Socket socket, const char* host, uint64_t timeout, Socket* sslsocket)
    {
        return New(socket, host, timeout, 0, sslsocket);
    }

    Result New(dmSocket::Socket socket, const char* host, uint64_t timeout, int* cancelflag, Socket* sslsocket)
    {
        // Stream setup, waiting for readiness and evaluating trust share one deadline.
        uint64_t deadline = timeout ? dmTime::GetMonotonicTime() + timeout : 0;
        if (sslsocket == 0)
        {
            return RESULT_UNKNOWN;
        }
        *sslsocket = INVALID_SOCKET_HANDLE;

        CFReadStreamRef read_stream = 0;
        CFWriteStreamRef write_stream = 0;
        CFStreamCreatePairWithSocket(kCFAllocatorDefault, (CFSocketNativeHandle)socket, &read_stream, &write_stream);
        if (read_stream == 0 || write_stream == 0)
        {
            if (read_stream != 0)
            {
                CFRelease(read_stream);
            }
            if (write_stream != 0)
            {
                CFRelease(write_stream);
            }
            return RESULT_SSL_INIT_FAILED;
        }

        // Disable CFStream's automatic validation. When a CA bundle is configured,
        // Defold evaluates peer trust using that bundle as the sole source of anchors.
        CFStringRef peer_name = host != 0 ? CFStringCreateWithCString(kCFAllocatorDefault, host, kCFStringEncodingUTF8) : 0;
        const void* keys[] = { kCFStreamSSLLevel, kCFStreamSSLPeerName, kCFStreamSSLValidatesCertificateChain };
        const void* values[] = { kCFStreamSocketSecurityLevelNegotiatedSSL, peer_name != 0 ? (CFTypeRef)peer_name : (CFTypeRef)kCFNull, kCFBooleanFalse };
        CFDictionaryRef settings = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

        bool ok = settings != 0 &&
                  SetStreamProperty(read_stream, write_stream, kCFStreamPropertyShouldCloseNativeSocket, kCFBooleanFalse) &&
                  SetStreamProperty(read_stream, write_stream, kCFStreamPropertySSLSettings, settings);

        if (settings != 0)
        {
            CFRelease(settings);
        }
        if (peer_name != 0)
        {
            CFRelease(peer_name);
        }

        Socket ssl_socket = ok ? (Socket)malloc(sizeof(SSLSocket)) : 0;
        if (ssl_socket == 0)
        {
            CFRelease(read_stream);
            CFRelease(write_stream);
            return RESULT_SSL_INIT_FAILED;
        }

        ssl_socket->m_Socket      = socket;
        ssl_socket->m_ReadStream  = read_stream;
        ssl_socket->m_WriteStream = write_stream;
        ssl_socket->m_RunLoop     = 0;

        dmSocket::SetSendTimeout(socket, timeout);
        dmSocket::SetReceiveTimeout(socket, timeout);
        dmSocket::SetBlocking(socket, false);

        // Verified connections switch to the default run loop mode after the
        // handshake. Unverified connections use it from the start.
        Result result;
        if (g_TrustedCertificates != 0)
        {
            result = OpenVerifiedStreams(read_stream, write_stream, deadline, cancelflag);
            if (result == RESULT_OK)
            {
                EnsureStreamsScheduledOnCurrentRunLoop(ssl_socket);
            }
        }
        else
        {
            EnsureStreamsScheduledOnCurrentRunLoop(ssl_socket);
            result = OpenStreams(read_stream, write_stream);
        }

        if (result != RESULT_OK)
        {
            Delete(ssl_socket);
            return result;
        }

        *sslsocket = ssl_socket;
        return RESULT_OK;
    }

    Result Delete(Socket socket)
    {
        if (socket == INVALID_SOCKET_HANDLE)
        {
            return RESULT_OK;
        }

        if (socket->m_RunLoop != 0)
        {
            UnscheduleStreams(socket->m_ReadStream, socket->m_WriteStream, socket->m_RunLoop, kCFRunLoopDefaultMode);
            CFRelease(socket->m_RunLoop);
        }

        CFReadStreamClose(socket->m_ReadStream);
        CFWriteStreamClose(socket->m_WriteStream);
        CFRelease(socket->m_ReadStream);
        CFRelease(socket->m_WriteStream);
        free(socket);
        return RESULT_OK;
    }

    dmSocket::Result Send(Socket socket, const void* buffer, int length, int* sent_bytes)
    {
        if (sent_bytes != 0)
        {
            *sent_bytes = 0;
        }

        EnsureStreamsScheduledOnCurrentRunLoop(socket);
        if (!CFWriteStreamCanAcceptBytes(socket->m_WriteStream))
        {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, true);
            return WriteStreamNotReadyResult(socket->m_WriteStream);
        }

        CFIndex result = CFWriteStreamWrite(socket->m_WriteStream, (const UInt8*)buffer, length);
        if (result > 0)
        {
            if (sent_bytes != 0)
            {
                *sent_bytes = (int)result;
            }
            return dmSocket::RESULT_OK;
        }
        if (result == 0)
        {
            return dmSocket::RESULT_WOULDBLOCK;
        }
        return StreamErrorToSocketResult(CFWriteStreamGetError(socket->m_WriteStream));
    }

    dmSocket::Result Receive(Socket socket, void* buffer, int length, int* received_bytes)
    {
        if (received_bytes != 0)
        {
            *received_bytes = 0;
        }

        EnsureStreamsScheduledOnCurrentRunLoop(socket);
        if (!CFReadStreamHasBytesAvailable(socket->m_ReadStream))
        {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, true);
            return ReadStreamNotReadyResult(socket->m_ReadStream);
        }

        CFIndex result = CFReadStreamRead(socket->m_ReadStream, (UInt8*)buffer, length);
        if (result > 0)
        {
            if (received_bytes != 0)
            {
                *received_bytes = (int)result;
            }
            return dmSocket::RESULT_OK;
        }
        if (result == 0)
        {
            return dmSocket::RESULT_CONNRESET;
        }
        return StreamErrorToSocketResult(CFReadStreamGetError(socket->m_ReadStream));
    }

    dmSocket::Result SetReceiveTimeout(Socket socket, uint64_t timeout)
    {
        return dmSocket::SetReceiveTimeout(socket->m_Socket, timeout);
    }
}
