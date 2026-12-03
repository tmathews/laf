// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/event_queue.h"

#include "base/log.h"
#include "base/scoped_value.h"
#include "base/time.h"
#include "os/wayland/wayland.h"

#include <wayland-client.h>

#include <cerrno>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace os {

EventQueueWayland::EventQueueWayland() : m_sleeping(false)
{
  m_wakeupFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
}

EventQueueWayland::~EventQueueWayland()
{
  if (m_wakeupFd >= 0)
    close(m_wakeupFd);
}

void EventQueueWayland::queueEvent(const Event& ev)
{
  m_events.push(ev);
  if (m_sleeping)
    eventfd_write(m_wakeupFd, 1);
}

void EventQueueWayland::getEvent(Event& ev, double timeout)
{
  ev.setWindow(nullptr);

  int msecs = 0;
  if (m_events.empty()) {
    if (timeout == kWithoutTimeout)
      msecs = -1;
    else if (timeout > 0.0)
      msecs = int(timeout * 1000.0);
  }

  readEvents(msecs);

  if (!m_events.try_pop(ev))
    ev.setType(Event::None);
}

void EventQueueWayland::clearEvents()
{
  m_events.clear();
}

void EventQueueWayland::readEvents(const int msecsTimeout)
{
  Wayland* wl = Wayland::instance();
  wl_display* display = (wl ? wl->display() : nullptr);

  if (display) {
    if (wl_display_get_error(display))
      wl->connectionLost();

    // Dispatch events that were already read (e.g. during a
    // roundtrip) before waiting for new ones.
    while (wl_display_prepare_read(display) != 0) {
      if (wl_display_dispatch_pending(display) < 0)
        wl->connectionLost();
    }

    // Send our requests. If the socket buffer is full we just try
    // again in the next iteration.
    if (wl_display_flush(display) < 0 && errno != EAGAIN) {
      wl_display_cancel_read(display);
      wl->connectionLost();
    }
  }

  pollfd fds[3];
  int nfds = 0;
  int wlIndex = -1, repeatIndex = -1;

  fds[nfds++] = { m_wakeupFd, POLLIN, 0 };
  if (display) {
    wlIndex = nfds;
    fds[nfds++] = { wl_display_get_fd(display), POLLIN, 0 };
    if (wl->repeatFd() >= 0) {
      repeatIndex = nfds;
      fds[nfds++] = { wl->repeatFd(), POLLIN, 0 };
    }
  }

  int ret;
  {
    // Reset the wakeup flag
    eventfd_t value = 0;
    eventfd_read(m_wakeupFd, &value);

    base::ScopedValue sleeping(m_sleeping, msecsTimeout != 0);
    // An event could be queued from other thread just before setting
    // m_sleeping=true, don't wait in that case.
    const int msecs = (msecsTimeout != 0 && !m_events.empty() ? 0 : msecsTimeout);
    do {
      ret = poll(fds, nfds, msecs);
    } while (ret < 0 && errno == EINTR);
  }

  if (display) {
    if (ret > 0 && (fds[wlIndex].revents & (POLLIN | POLLHUP | POLLERR))) {
      if (wl_display_read_events(display) < 0)
        wl->connectionLost();
    }
    else
      wl_display_cancel_read(display);

    if (ret > 0 && repeatIndex >= 0 && (fds[repeatIndex].revents & POLLIN))
      wl->handleRepeatTimer();

    if (wl_display_dispatch_pending(display) < 0)
      wl->connectionLost();
    wl->afterDispatch();
    wl_display_flush(display);
  }
}

} // namespace os
