#!/usr/bin/env python3
import argparse
import socket
import struct
import time

ORDER_MAGIC = 0x4846544F
EXEC_MAGIC = 0x48465445

CLIENT_ORDER_FMT = "<IIIBBBBQQqqQ"  # 56 bytes
EXEC_REPORT_FMT = "<IIIBBBBQQQQqqqQ"  # 80 bytes


def pack_order(client_id, cl_order_id, side, price_ticks, qty,
               msg_type=1, order_type=0, tif=0, orig_cl_order_id=0, symbol_id=1):
    return struct.pack(
        CLIENT_ORDER_FMT,
        ORDER_MAGIC, symbol_id, client_id,
        msg_type, side, order_type, tif,
        cl_order_id, orig_cl_order_id,
        price_ticks, qty, time.monotonic_ns(),
    )


def recv_exact_frames(sock, fmt, count, timeout=3.0):
    size = struct.calcsize(fmt)
    buf = bytearray()
    out = []
    sock.settimeout(timeout)
    deadline = time.monotonic() + timeout
    while len(out) < count and time.monotonic() < deadline:
        chunk = sock.recv(4096)
        if not chunk:
            break
        buf.extend(chunk)
        while len(buf) >= size:
            out.append(struct.unpack(fmt, bytes(buf[:size])))
            del buf[:size]
    return out


def main():
    parser = argparse.ArgumentParser(description="Synthetic load client for sim_exchange")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--order-port", type=int, default=9001)
    parser.add_argument("--dc-port", type=int, default=9002)
    parser.add_argument("--orders", type=int, default=500)
    args = parser.parse_args()

    maker = socket.create_connection((args.host, args.order_port))
    taker = socket.create_connection((args.host, args.order_port))
    dc = socket.create_connection((args.host, args.dc_port))

    time.sleep(0.02)

    for i in range(1, args.orders + 1):
        px = 1_000_000 + (i % 3500) * 100
        maker.sendall(pack_order(1, i, 1, px, 100))

    m_acks = recv_exact_frames(maker, EXEC_REPORT_FMT, args.orders)
    assert len(m_acks) == args.orders

    for i in range(1, args.orders + 1):
        px = 1_000_000 + (i % 3500) * 100
        taker.sendall(pack_order(2, i * 2 - 1, 0, px, 60))
        taker.sendall(pack_order(2, i * 2, 0, px, 40))

    # Trigger an intentional reject (invalid qty = 0)
    taker.sendall(pack_order(2, args.orders * 2 + 1, 0, 1_000_000, 0))

    m_fills = recv_exact_frames(maker, EXEC_REPORT_FMT, 2 * args.orders)
    t_execs = recv_exact_frames(taker, EXEC_REPORT_FMT, 4 * args.orders + 1)
    m_execs = m_acks + m_fills
    dc_execs = recv_exact_frames(dc, EXEC_REPORT_FMT, len(m_execs) + len(t_execs))

    assert len(m_fills) == 2 * args.orders, (
        f"maker fills expected {2 * args.orders}, got {len(m_fills)}"
    )
    assert len(t_execs) == 4 * args.orders + 1, (
        f"taker expected {4 * args.orders + 1}, got {len(t_execs)}"
    )
    assert len(dc_execs) == len(m_execs) + len(t_execs), (
        f"drop-copy expected {len(m_execs) + len(t_execs)}, got {len(dc_execs)}"
    )

    assert any(r[3] == 2 for r in m_fills), "expected PartialFill on maker"
    assert any(r[3] == 3 for r in m_fills), "expected Fill on maker"
    assert t_execs[-1][3] == 6, "expected final order to be rejected"

    gw_by_exec_id = {r[8]: r for r in (m_execs + t_execs)}
    for dc_r in dc_execs:
        assert dc_r[0] == EXEC_MAGIC
        assert dc_r[6] == 1, "drop_copy flag must be 1"
        gw_r = gw_by_exec_id[dc_r[8]]
        assert gw_r[:6] == dc_r[:6] and gw_r[7:] == dc_r[7:], "drop-copy parity mismatch"

    print(
        f"PASS: orders={args.orders}, maker_execs={len(m_execs)}, "
        f"taker_execs={len(t_execs)}, drop_copy_parity={len(dc_execs)}/{len(dc_execs)}"
    )
    maker.close()
    taker.close()
    dc.close()


if __name__ == "__main__":
    main()
