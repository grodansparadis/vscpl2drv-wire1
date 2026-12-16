// vscpl2drv-wire1.cpp : Defines the initialization routines for the
// DLL/shared object.
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU Lesser General Public License
// as published by the Free Software Foundation; either version
// 2 of the License, or (at your option) any later version.
//
// This file is part of the VSCP (http://www.vscp.org)
//
// Copyright (C) 2000-2026 Ake Hedman  and contributors,
// the VSCP Project, <akhe@vscp.org>
//
// This file is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with this file see the file COPYING.  If not, write to
// the Free Software Foundation, 59 Temple Place - Suite 330,
// Boston, MA 02111-1307, USA.
//

#ifdef __GNUG__
// #pragma implementation
#endif


#include <map>
#include <string>

#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>

#include <vscp.h>
#include <vscphelper.h>

#include "wire1.h"
#include "version.h"
#include "vscpl2drv-wire1.h"

void
_init() __attribute__((constructor));
void
_fini() __attribute__((destructor));

// This map holds driver handles/objects
static std::map<long, CWire1Drv *> g_ifMap;

// Mutex for the map object. Initialised statically: _init() below is only
// called on Linux, and Windows has no shared object constructor.
static pthread_mutex_t g_mapMutex = PTHREAD_MUTEX_INITIALIZER;

////////////////////////////////////////////////////////////////////////////
// DLL constructor
//

void
_init()
{
  // g_mapMutex is initialised statically
}

////////////////////////////////////////////////////////////////////////////
// DLL destructor
//

void
_fini()
{
  // If empty - nothing to do
  if (g_ifMap.empty())
    return;

  // Remove orphan objects
  pthread_mutex_lock(&g_mapMutex);

  for (std::map<long, CWire1Drv *>::iterator it = g_ifMap.begin(); it != g_ifMap.end(); ++it) {

    CWire1Drv *pif = it->second;
    if (NULL != pif) {
      delete pif;
      pif = NULL;
    }
  }

  g_ifMap.clear(); // Remove all items

  pthread_mutex_unlock(&g_mapMutex);
  pthread_mutex_destroy(&g_mapMutex);
}

///////////////////////////////////////////////////////////////////////////////
// addDriverObject
//

long
addDriverObject(CWire1Drv *pif)
{
  std::map<long, CWire1Drv *>::iterator it;
  long h = 0;

  pthread_mutex_lock(&g_mapMutex);

  // Find free handle
  while (true) {
    if (g_ifMap.end() == (it = g_ifMap.find(h)))
      break;
    h++;
  }

  g_ifMap[h] = pif;
  h += 1681;

  pthread_mutex_unlock(&g_mapMutex);

  return h;
}

///////////////////////////////////////////////////////////////////////////////
// getDriverObject
//

CWire1Drv *
getDriverObject(long h)
{
  std::map<long, CWire1Drv *>::iterator it;
  long idx = h - 1681;

  // Check if valid handle
  if (idx < 0) {
    return NULL;
  }

  it = g_ifMap.find(idx);
  if (it != g_ifMap.end()) {
    return it->second;
  }

  return NULL;
}

///////////////////////////////////////////////////////////////////////////////
// removeDriverObject
//

void
removeDriverObject(long h)
{
  std::map<long, CWire1Drv *>::iterator it;
  long idx = h - 1681;

  // Check if valid handle
  if (idx < 0) {
    return;
  }

  pthread_mutex_lock(&g_mapMutex);
  it = g_ifMap.find(idx);
  if (it != g_ifMap.end()) {
    CWire1Drv *pObj = it->second;
    if (NULL != pObj) {
      delete pObj;
      pObj = NULL;
    }
    g_ifMap.erase(it);
  }
  pthread_mutex_unlock(&g_mapMutex);
}

///////////////////////////////////////////////////////////////////////////////
//                      V S C P   D R I V E R -  A P I
///////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////
// VSCPOpen
//

extern "C" long
VSCPOpen(const char *pPathConfig, const char *pguid)
{
  long h = 0;

  CWire1Drv *pdrvObj = new CWire1Drv();
  if (NULL != pdrvObj) {

    std::string path = pPathConfig;
    if (path.length() && (VSCP_ERROR_SUCCESS == pdrvObj->open(path, (const uint8_t *) pguid))) {

      if (!(h = addDriverObject(pdrvObj))) {
        delete pdrvObj;
      }
    }
    else {
      delete pdrvObj;
    }
  }

  return h;
}

///////////////////////////////////////////////////////////////////////////////
//  VSCPClose
//

extern "C" int
VSCPClose(long handle)
{
  CWire1Drv *pdrvObj = getDriverObject(handle);
  if (NULL == pdrvObj) {
    return 0;
  }

  pdrvObj->close();
  removeDriverObject(handle);

  return CANAL_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
//  VSCPWrite
//

extern "C" int
VSCPWrite(long handle, const vscpEvent *pEvent, unsigned long timeout)
{
  CWire1Drv *pdrvObj = getDriverObject(handle);
  if (NULL == pdrvObj) {
    return CANAL_ERROR_MEMORY;
  }

  // Copy event
  vscpEvent *pEventCopy = new vscpEvent;
  if (NULL == pEventCopy) {
    return CANAL_ERROR_MEMORY;
  }

  // Make copy of event
  vscp_copyEvent(pEventCopy, pEvent);

  // Let driver own copy (driver will free it)
  if (VSCP_ERROR_SUCCESS != pdrvObj->addEvent2SendQueue(pEventCopy)) {
    vscp_deleteEvent_v2(&pEventCopy);
    return CANAL_ERROR_FIFO_FULL;
  }

  return CANAL_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
//  VSCPRead
//

extern "C" int
VSCPRead(long handle, vscpEvent *pEvent, unsigned long timeout)
{
  int rv = 0;

  // Check pointer
  if (NULL == pEvent) {
    return CANAL_ERROR_PARAMETER;
  }

  CWire1Drv *pdrvObj = getDriverObject(handle);
  if (NULL == pdrvObj) {
    return CANAL_ERROR_MEMORY;
  }

  // vscp_sem_wait returns 0 when an event is there. A timeout is -1 with
  // errno ETIMEDOUT on Linux, but ETIMEDOUT itself on Windows. It refuses
  // waits of four seconds or more, so a long timeout is waited for in parts.
  unsigned long left = timeout;
  for (;;) {
    uint32_t part = (left > 1000) ? 1000 : static_cast<uint32_t>(left);
    errno         = 0;
    rv            = vscp_sem_wait(&pdrvObj->m_semReceiveQueue, part);
    bool bTimeout = (ETIMEDOUT == rv) || ((0 != rv) && (ETIMEDOUT == errno));
    if (!bTimeout) {
      break;
    }
    if (left <= part) {
      return CANAL_ERROR_TIMEOUT;
    }
    left -= part;
  }
  if (0 != rv) {
    if (EINTR == errno) {
      spdlog::error("[vscpl2drv-wire1] Interrupted by a signal handler");
      return CANAL_ERROR_INTERNAL;
    }
    else if (EINVAL == errno) {
      spdlog::error("[vscpl2drv-wire1] Invalid semaphore (timeout)");
      return CANAL_ERROR_INTERNAL;
    }
    else if (EAGAIN == errno) {
      spdlog::error("[vscpl2drv-wire1] Blocking error");
      return CANAL_ERROR_INTERNAL;
    }
    else {
      spdlog::error("[vscpl2drv-wire1] Unknown error");
      return CANAL_ERROR_INTERNAL;
    }
  }

  pthread_mutex_lock(&pdrvObj->m_mutexReceiveQueue);
  if (pdrvObj->m_receiveQueue.empty()) {
    // Never take from an empty queue (undefined behaviour)
    pthread_mutex_unlock(&pdrvObj->m_mutexReceiveQueue);
    return CANAL_ERROR_FIFO_EMPTY;
  }
  vscpEvent *pLocalEvent = pdrvObj->m_receiveQueue.front();
  pdrvObj->m_receiveQueue.pop_front();
  pthread_mutex_unlock(&pdrvObj->m_mutexReceiveQueue);
  if (NULL == pLocalEvent) {
    return CANAL_ERROR_MEMORY;
  }

  vscp_copyEvent(pEvent, pLocalEvent);
  vscp_deleteEvent_v2(&pLocalEvent);

  return CANAL_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// VSCPGetVersion
//

extern "C" unsigned long
VSCPGetVersion(void)
{
  // major << 24 | minor << 16 | release << 8 | build. The year does not fit
  // in a byte, so it is given as two digits (2026.12.1 is 26.12.1.0), and the
  // value fits in 32 bits (unsigned long is 32 bits on Windows).
  unsigned long ver = (static_cast<unsigned long>(VSCPL2DRV_WIRE1_MAJOR_VERSION % 100) << 24) |
                      (static_cast<unsigned long>(VSCPL2DRV_WIRE1_MINOR_VERSION & 0xFF) << 16) |
                      (static_cast<unsigned long>(VSCPL2DRV_WIRE1_PATCH_VERSION & 0xFF) << 8);
  return ver;
}

///////////////////////////////////////////////////////////////////////////////
// VSCPGetVendorString
//

extern "C" const char *
VSCPGetVendorString(void)
{
  return VSCP_DLL_VENDOR;
}
