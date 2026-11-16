#ifndef LINKS2_PSP_NET_COMPAT_H
#define LINKS2_PSP_NET_COMPAT_H

#include <errno.h>

#ifdef PSP
/*
 * PSP hardware normally reports EINPROGRESS for a nonblocking TCP connect.
 * PPSSPP's Winsock compatibility maps both EAGAIN/EWOULDBLOCK and
 * EINPROGRESS to WSAEWOULDBLOCK.  All four values mean that connect has not
 * completed yet; select() readiness followed by SO_ERROR gives the result.
 */
static int links2_psp_connect_is_pending(int error)
{
    return error == EINPROGRESS || error == EALREADY ||
           error == EAGAIN || error == EWOULDBLOCK;
}

/* Some real PSP sceNetInet implementations return PSP error values through
 * SO_ERROR (e.g. 0x8001006f for ECONNREFUSED).  Convert those to errno.  An
 * unknown negative value is an error, never a successful connection.
 */
static int links2_psp_normalize_so_error(int error)
{
    unsigned int raw = (unsigned int)error;

    if ((raw & 0xffff0000U) == 0x80010000U)
        return (int)(raw & 0x0000ffffU);
    if (error < 0)
        return EIO;
    return error;
}
#endif /* PSP */

#endif /* LINKS2_PSP_NET_COMPAT_H */
