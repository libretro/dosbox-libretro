// This is copyrighted software. More information is at the end of this file.
#include "emu_thread.h"

#include "libretro_dosbox.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

// The emulation thread marks itself; every other thread is the frontend's. A
// thread id taken when the library is loaded is not the thread retro_run()
// comes on in every frontend (Kodi runs the game loop on a thread of its own,
// issue #155), and the two threads then both waited.
static thread_local bool is_emu_thread = false;
static bool use_spinlock = false;

// For CV-based waiting.
static bool emu_keep_waiting = true;
static bool main_keep_waiting = true;
static std::condition_variable emu_cv;
static std::condition_variable main_cv;
static std::mutex emu_mutex;
static std::mutex main_mutex;

// For spinning.
static std::atomic_flag emu_flag = ATOMIC_FLAG_INIT;
static std::atomic_flag main_flag = ATOMIC_FLAG_INIT;

static void switchToEmuWait()
{
    std::unique_lock emu_lock(emu_mutex);
    emu_keep_waiting = false;
    if (dosbox_exit) {
        emu_lock.unlock();
        emu_cv.notify_one();
        return;
    }
    emu_lock.unlock();
    std::unique_lock main_lock(main_mutex);
    emu_cv.notify_one();
    if (frontend_exit) {
        return;
    }
    main_keep_waiting = true;
    main_cv.wait(main_lock, [] { return !main_keep_waiting; });
}

static void switchToMainWait()
{
    std::unique_lock main_lock(main_mutex);
    main_keep_waiting = false;
    if (frontend_exit) {
        throw EmuThreadCanceled();
    }
    main_lock.unlock();
    std::unique_lock emu_lock(emu_mutex);
    main_cv.notify_one();
    emu_keep_waiting = true;
    emu_cv.wait(emu_lock, [] { return !emu_keep_waiting; });
}

static void switchToEmuSpin()
{
    main_flag.test_and_set(std::memory_order_acquire);
    emu_flag.clear(std::memory_order_release);
    while (main_flag.test_and_set(std::memory_order_acquire)) {
        if (dosbox_exit || frontend_exit) {
            return;
        }
    }
}

static void switchToMainSpin()
{
    emu_flag.test_and_set(std::memory_order_acquire);
    main_flag.clear(std::memory_order_release);
    while (emu_flag.test_and_set(std::memory_order_acquire)) {
        if (frontend_exit) {
            throw EmuThreadCanceled();
        }
    }
}

static void switchToEmuThread()
{
    const bool was_using_spinlock = use_spinlock;

    if (use_spinlock) {
        switchToEmuSpin();
    } else {
        switchToEmuWait();
    }
    if (was_using_spinlock != use_spinlock) {
        if (use_spinlock) {
            switchToEmuSpin();
        } else {
            switchToEmuWait();
        }
    }
}

static void switchToMainThread()
{
    const bool was_using_spinlock = use_spinlock;

    if (use_spinlock) {
        switchToMainSpin();
    } else {
        switchToMainWait();
    }
    if (was_using_spinlock != use_spinlock) {
        if (use_spinlock) {
            switchToMainSpin();
        } else {
            switchToMainWait();
        }
    }
}

void markEmuThread()
{
    is_emu_thread = true;
}

auto switchThread(const ThreadSwitchReason reason) -> ThreadSwitchReason
{
    static ThreadSwitchReason switch_reason = ThreadSwitchReason::None;

    switch_reason = reason;
    if (!is_emu_thread) {
        switchToEmuThread();
    } else {
        switchToMainThread();
    }
    return switch_reason;
}

void useSpinlockThreadSync(const bool use_spinlock_)
{
    if (use_spinlock_ == ::use_spinlock) {
        return;
    }

    ::use_spinlock = use_spinlock_;

    if (!is_emu_thread) {
        if (use_spinlock_) {
            std::unique_lock emu_lock(emu_mutex);
            emu_keep_waiting = false;
            emu_lock.unlock();
            emu_cv.notify_one();
        } else {
            emu_flag.clear(std::memory_order_release);
        }
    } else {
        if (use_spinlock_) {
            std::unique_lock main_lock(emu_mutex);
            main_keep_waiting = false;
            main_lock.unlock();
            main_cv.notify_one();
        } else {
            main_flag.clear(std::memory_order_release);
        }
    }
}

/*

Copyright (C) 2019 Nikos Chantziaras.

This file is part of DOSBox-core.

DOSBox-core is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 2 of the License, or (at your option) any later
version.

DOSBox-core is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR
A PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
DOSBox-core. If not, see <https://www.gnu.org/licenses/>.

*/

#if defined(__SWITCH2__)
// Switch 2 (libounce): a new thread gets a small stack by default, too
// small for the emulation thread (DOSBox's shell and CPU core), which
// crashed as soon as the content started. libstdc++'s std::thread start
// with an 8 MB stack; the core is linked with -Bsymbolic, so its own
// std::threads start here.
#include <memory>
#include <pthread.h>
#include <system_error>

void std::thread::_M_start_thread(std::thread::_State_ptr state, void (*)())
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8 * 1024 * 1024);
    const int err = pthread_create(
        &_M_id._M_thread, &attr,
        [](void* param) -> void* {
            std::unique_ptr<std::thread::_State> run(static_cast<std::thread::_State*>(param));
            run->_M_run();
            return nullptr;
        },
        state.get());
    pthread_attr_destroy(&attr);
    if (err)
        std::__throw_system_error(err);
    state.release();
}
#endif
