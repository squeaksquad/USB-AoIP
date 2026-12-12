#include "prime_return.hpp"
#include <cassert>

using usb16x16::owner::ReturnPrime;

int main() {
    ReturnPrime prime;
    prime.top_up(2576, 91);
    assert(prime.held == 0 && prime.drop(2576) == 72);
    prime.armed = true;
    for (auto written : {2485, 2486, 2573, 2574, 2576, 2577}) {
        for (int room = 84; room <= 96; ++room) {
            prime.top_up(written, room);
            assert(prime.held >= 0 && prime.held <= room);
            assert(written - prime.held - prime.drop(written) == 2485 - 72);
        }
    }
    prime.top_up(2485, 88);
    assert(prime.held == 0);
    prime.top_up(2576, 90);
    assert(prime.held == 90 && prime.drop(2576) == 73);
    prime.top_up(2664, 178);
    assert(prime.held == 0 && prime.drop(2664) == 72);
    assert(prime.drop(0) == 72 && prime.drop(2472) == 72);
    assert(prime.drop(2473) == 60 && prime.drop(2497) == 84);
    assert(prime.drop(2498) == 72);
}
