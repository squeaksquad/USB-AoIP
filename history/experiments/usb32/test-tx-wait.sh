#!/bin/sh
# Emit a standalone Linux test of the owner's shutdown wait. No ALSA or audio.
# From the main checkout run sh history/experiments/usb32/test-tx-wait.sh > test.cpp
# On Linux run g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror test.cpp -lpthread -o test && ./test
set -eu
cat <<'CPP'
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <cerrno>
#include <algorithm>
#include <thread>
#include <atomic>
#include <cassert>
#include <dirent.h>
#include <unistd.h>
#include <time.h>
CPP
sed -n '/^std::int64_t now_ns()/,/^}/p; /^unsigned thread_inventory(/,/^}/p; /^const char\* wait_for_tx_exit(/,/^}/p' dante/owner/main.cpp
cat <<'CPP'
int main() {
    assert(!strcmp(wait_for_tx_exit(0), "missing"));
    std::atomic<bool> ready{false}, release{false};
    std::thread tx([&]{
        assert(pthread_setname_np(pthread_self(), "flows TX")==0);
        ready=true;
        while (!release.load()) usleep(1000);
        usleep(15000);
    });
    while (!ready.load()) usleep(1000);
    unsigned tid=0;
    thread_inventory("test",true,&tid);
    assert(tid && tid!=static_cast<unsigned>(getpid()));
    auto start=now_ns();
    assert(!strcmp(wait_for_tx_exit(tid),"timeout"));
    auto elapsed=now_ns()-start;
    assert(elapsed>=250000000 && elapsed<350000000);
    release=true;
    assert(!strcmp(wait_for_tx_exit(tid),"exited"));
    tx.join();
    assert(!strcmp(wait_for_tx_exit(tid),"exited"));
    printf("PASS missing, timeout %lld us, delayed exit, already exited\n",(long long)(elapsed/1000));
}
CPP
