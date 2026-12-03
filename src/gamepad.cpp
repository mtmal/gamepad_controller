////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2022 Mateusz Malinowski
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//
// This class is based on Jason White's code found in
// https://gist.github.com/jasonwhite/c5b2048c15993d285130#file-joystick-c
////////////////////////////////////////////////////////////////////////////////

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <linux/joystick.h>
#include <generic_listener.h>
#include "gamepad.h"

namespace
{
/** How long a single wait for events may block, in ms (bounds the stopThread() latency). */
constexpr int POLL_TIMEOUT_MS = 100;
/** How many poll timeouts to wait between reconnection attempts. */
constexpr int RECONNECT_PERIODS = 10;
} /* end of anonymous namespace */

Gamepad::Gamepad() 
: GenericTalker<GamepadEventData>(),
  GenericThread<Gamepad>(),
  mDevice(-1),
  mDevicePath{}
{
}

Gamepad::~Gamepad()
{
    stopThread();
    unregisterAll();
    closeDevice();
}

bool Gamepad::initialise(const char* device)
{
    closeDevice();
    strncpy(mDevicePath, device, sizeof(mDevicePath) - 1);
    mDevicePath[sizeof(mDevicePath) - 1] = '\0';
    mDevice = open(mDevicePath, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    return mDevice >= 0;
}

void Gamepad::closeDevice()
{
    if (mDevice >= 0)
    {
        close(mDevice);
        mDevice = -1;
    }
}

void* Gamepad::threadBody()
{
    struct js_event event;
    GamepadEventData eventData;
    struct pollfd pfd;
    int reconnectCounter = 0;

    while (isRunning())
    {
        if (mDevice < 0)
        {
            /* Disconnected: try to reopen now and then, sleeping on poll's timeout meanwhile. */
            if (++reconnectCounter >= RECONNECT_PERIODS)
            {
                reconnectCounter = 0;
                mDevice = open(mDevicePath, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
                if (mDevice >= 0)
                {
                    printf("Gamepad reconnected: %s \n", mDevicePath);
                }
            }
            poll(nullptr, 0, POLL_TIMEOUT_MS);
            continue;
        }

        pfd.fd = mDevice;
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, POLL_TIMEOUT_MS) <= 0)
        {
            continue; /* timeout or EINTR: re-check isRunning() */
        }

        ssize_t bytes = (pfd.revents & POLLIN) ? read(mDevice, &event, sizeof(event)) : -1;
        if (bytes == sizeof(event))
        {
            /* JS_EVENT_INIT events (initial state on open) are ignored on purpose. */
            switch (event.type)
            {
                case JS_EVENT_BUTTON:
                    // fall-through
                case JS_EVENT_AXIS:
                    eventData.mIsAxis = (JS_EVENT_AXIS == event.type);
                    eventData.mNumber = event.number;
                    eventData.mValue = event.value;
                    eventData.mDisconnected = false;
                    notifyListeners(eventData);
                    break;
                default:
                    break;
            }
        }
        else if (bytes < 0 && (errno == EAGAIN || errno == EINTR) && !(pfd.revents & (POLLERR | POLLHUP | POLLNVAL)))
        {
            continue;
        }
        else
        {
            /* Device gone (unplugged, out of range, battery): tell listeners once, so they can stop the robot. */
            printf("Gamepad lost: %s \n", (bytes < 0) ? strerror(errno) : (bytes == 0 ? "device closed" : "short read"));
            closeDevice();
            reconnectCounter = 0;
            eventData.mIsAxis = 0;
            eventData.mNumber = 0;
            eventData.mValue = 0;
            eventData.mDisconnected = true;
            notifyListeners(eventData);
        }
    }
    return nullptr;
}
