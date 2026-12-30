#include "Vuart_core_sim_wrap.h"
#include "verilated.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

double sc_time_stamp() { return 0.0; }

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);

    uint8_t sendByte = 0xA5;
    uint8_t expectByte = 0xA5;
    int stopLowOffset = -1; // monitor fault injection, never drives the DUT
    for (int i = 1; i + 1 < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--send") {
            sendByte = static_cast<uint8_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (arg == "--expect") {
            expectByte = static_cast<uint8_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (arg == "--monitor-stop-low-offset") {
            stopLowOffset = std::atoi(argv[++i]);
            if (stopLowOffset < 0 || stopLowOffset >= 32) return 2;
        }
    }

    auto* dut = new Vuart_core_sim_wrap;
    auto tick = [&](int cycle) {
        dut->clk_i = 0;
        dut->eval();
        dut->clk_i = 1;
        dut->eval();
        (void)cycle;
    };

    // NCO = 0x8000 => tick_baud_x16 every 2 clk cycles => 32 clk cycles per serial bit.
    dut->rst_ni = 0;
    dut->tx_en_i = 0;
    dut->nco_i = 0x8000;
    dut->wdata_i = 0;
    dut->wdata_qe_i = 0;

    for (int c = 0; c < 6; ++c) {
        tick(c);
    }
    if (dut->tx_o != 1) {
        std::cerr << "FAIL: tx_o not idle-high under reset\n";
        delete dut;
        return 1;
    }

    // Release reset and enable TX.
    dut->rst_ni = 1;
    dut->tx_en_i = 1;
    for (int c = 0; c < 4; ++c) {
        tick(c);
    }
    if (dut->tx_o != 1 || dut->status_txfull_o != 0) {
        std::cerr << "FAIL: tx not idle-high or FIFO unexpectedly full before write\n";
        delete dut;
        return 1;
    }

    // Pulse reg2hw.wdata.qe once for 1 cycle.
    dut->wdata_i = sendByte;
    dut->wdata_qe_i = 1;
    tick(10);
    dut->wdata_qe_i = 0;
    dut->wdata_i = 0;

    // External monitor: watches ONLY tx_o and clk cycle count for frame decoding,
    // while independently logging status_txempty_o, status_txidle_o, intr_tx_done_o.
    const int kBitClks = 32;
    const int kMaxCycles = 800;

    int prevTx = dut->tx_o;
    int startEdgeCycle = -1;
    int txemptyCycleAfterStart = -1;
    int txidleRiseCycle = -1;
    int intrTxDoneRiseCycle = -1;
    int prevTxidle = dut->status_txidle_o;
    int prevIntr = dut->intr_tx_done_o;

    bool capturing = false;
    int bitIndex = 0;      // 0 = start, 1..8 = data LSB..MSB, 9 = stop
    int nextSampleCycle = -1;
    int stopFullEndCycle = -1;
    bool startBitValid = false;
    bool stopBitCenterHigh = false;
    bool stopBitFullPeriodHigh = true;
    uint8_t decodedByte = 0;
    bool frameCompleted = false;

    for (int cycle = 11; cycle < kMaxCycles; ++cycle) {
        tick(cycle);
        int tx = dut->tx_o;
        if (startEdgeCycle >= 0 && stopLowOffset >= 0 &&
            cycle == startEdgeCycle + 9 * kBitClks + stopLowOffset) tx = 0;
        const int txempty = dut->status_txempty_o;
        const int txidle = dut->status_txidle_o;
        const int intr = dut->intr_tx_done_o;

        if (!capturing && prevTx == 1 && tx == 0) {
            capturing = true;
            startEdgeCycle = cycle;
            stopFullEndCycle = startEdgeCycle + 10 * kBitClks;
            bitIndex = 0;
            nextSampleCycle = cycle + (kBitClks / 2);
        }

        if (startEdgeCycle >= 0 && txemptyCycleAfterStart < 0 && txempty == 1) {
            txemptyCycleAfterStart = cycle;
        }
        if (startEdgeCycle >= 0 && prevTxidle == 0 && txidle == 1 && txidleRiseCycle < 0) {
            txidleRiseCycle = cycle;
        }
        if (startEdgeCycle >= 0 && prevIntr == 0 && intr == 1 && intrTxDoneRiseCycle < 0) {
            intrTxDoneRiseCycle = cycle;
        }

        if (capturing) {
            if (cycle == nextSampleCycle) {
                if (bitIndex == 0) {
                    startBitValid = (tx == 0);
                } else if (bitIndex >= 1 && bitIndex <= 8) {
                    if (tx) {
                        decodedByte |= static_cast<uint8_t>(1u << (bitIndex - 1));
                    }
                } else if (bitIndex == 9) {
                    stopBitCenterHigh = (tx == 1);
                }
                if (bitIndex < 9) {
                    ++bitIndex;
                    nextSampleCycle += kBitClks;
                }
            }
            if (stopFullEndCycle >= 0 && cycle >= (stopFullEndCycle - kBitClks) && cycle <= stopFullEndCycle) {
                if (tx != 1) {
                    stopBitFullPeriodHigh = false;
                }
                if (cycle == stopFullEndCycle) {
                    frameCompleted = true;
                    break;
                }
            }
        }

        prevTx = tx;
        prevTxidle = txidle;
        prevIntr = intr;
    }

    std::cout << "uart_core_tx_sim: send=0x" << std::hex << static_cast<int>(sendByte)
              << " expect=0x" << static_cast<int>(expectByte)
              << " decoded=0x" << static_cast<int>(decodedByte) << std::dec
              << " start_edge=" << startEdgeCycle
              << " txempty_cycle=" << txemptyCycleAfterStart
              << " txidle_rise=" << txidleRiseCycle
              << " intr_tx_done_rise=" << intrTxDoneRiseCycle
              << " stop_full_end=" << stopFullEndCycle
              << " start_ok=" << (startBitValid ? 1 : 0)
              << " stop_center_ok=" << (stopBitCenterHigh ? 1 : 0)
              << " stop_full_ok=" << (stopBitFullPeriodHigh ? 1 : 0)
              << " completed=" << (frameCompleted ? 1 : 0) << "\n";

    delete dut;

    if (!frameCompleted || !startBitValid || !stopBitCenterHigh || !stopBitFullPeriodHigh) {
        std::cerr << "FAIL: invalid or incomplete UART TX 8N1 frame\n";
        return 1;
    }
    if (decodedByte != expectByte) {
        std::cerr << "FAIL: external decoded byte 0x" << std::hex << static_cast<int>(decodedByte)
                  << " != expected 0x" << static_cast<int>(expectByte) << std::dec << "\n";
        return 1;
    }
    return 0;
}
