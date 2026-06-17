#!/usr/bin/env python3
import argparse
import csv
import re
import zipfile


REQ_NAMES = {
    (0, 1, 0x0): "DP IDCODE",
    (0, 0, 0x0): "DP ABORT",
    (0, 1, 0x4): "DP CTRL/STAT",
    (0, 0, 0x4): "DP CTRL/STAT",
    (0, 0, 0x8): "DP SELECT",
    (0, 1, 0xC): "DP RDBUFF",
    (1, 0, 0x0): "AP CSW",
    (1, 0, 0x4): "AP TAR",
    (1, 0, 0xC): "AP DRW",
    (1, 1, 0x0): "AP CSW",
    (1, 1, 0x4): "AP TAR",
    (1, 1, 0xC): "AP DRW",
}


def load_sr(path):
    with zipfile.ZipFile(path) as z:
        metadata = z.read("metadata").decode("utf-8", "replace")
        def logic_chunk_key(name):
            match = re.fullmatch(r"logic-1-(\d+)", name)
            return int(match.group(1)) if match else -1
        raw = b"".join(
            z.read(name)
            for name in sorted(
                (name for name in z.namelist() if name.startswith("logic-1-")),
                key=logic_chunk_key,
            )
        )
    units = [raw[i] | (raw[i + 1] << 8) for i in range(0, len(raw), 2)]
    return metadata, units


def edge_stream(units, clk_bit, dio_bit, min_width):
    clk_mask = 1 << clk_bit
    dio_mask = 1 << dio_bit
    raw_edges = []
    prev = 1 if units[0] & clk_mask else 0
    for sample, value in enumerate(units[1:], 1):
        clk = 1 if value & clk_mask else 0
        if clk != prev:
            raw_edges.append((sample, clk))
            prev = clk

    filtered = []
    current = 1 if units[0] & clk_mask else 0
    i = 0
    while i < len(raw_edges):
        sample, level = raw_edges[i]
        j = i + 1
        if j < len(raw_edges) and raw_edges[j][0] - sample < min_width:
            i += 2
            continue
        current = level
        dio = 1 if units[sample] & dio_mask else 0
        filtered.append((sample, "R" if current else "F", dio))
        i += 1
    return filtered


def bits_to_u32(bits):
    value = 0
    for i, bit in enumerate(bits[:32]):
        value |= bit << i
    return value


def valid_request(bits):
    if len(bits) < 8:
        return None
    start, ap, rnw, a2, a3, parity, stop, park = bits[:8]
    if start != 1 or stop != 0 or park != 1:
        return None
    if parity != (ap ^ rnw ^ a2 ^ a3):
        return None
    addr = (a2 << 2) | (a3 << 3)
    req = sum(bit << i for i, bit in enumerate(bits[:8]))
    return req, ap, rnw, addr


def next_edge(edges, index, edge):
    while index < len(edges):
        if edges[index][1] == edge:
            return index
        index += 1
    return None


def decode(edges):
    records = []
    i = 0
    while i < len(edges) - 16:
        req_indices = []
        req_bits = []
        j = i
        for _ in range(8):
            j = next_edge(edges, j, "R")
            if j is None:
                return records
            req_indices.append(j)
            req_bits.append(edges[j][2])
            j += 1
        request = valid_request(req_bits)
        if not request:
            i += 1
            continue

        req, ap, rnw, addr = request
        ack_indices = []
        ack_bits = []
        j = next_edge(edges, j, "F")  # request park falling edge / turnaround area
        if j is None:
            break
        j += 1
        for _ in range(3):
            j = next_edge(edges, j, "F")
            if j is None:
                return records
            ack_indices.append(j)
            ack_bits.append(edges[j][2])
            j += 1
        ack = sum(bit << k for k, bit in enumerate(ack_bits))

        data = None
        parity = None
        data_ss = ""
        data_es = ""
        if ack == 1:
            data_edge = "F" if rnw else "R"
            if not rnw:
                for _ in range(2):
                    j = next_edge(edges, j, "R")
                    if j is None:
                        break
                    j += 1
            data_indices = []
            data_bits = []
            for _ in range(32):
                j = next_edge(edges, j, data_edge)
                if j is None:
                    return records
                data_indices.append(j)
                data_bits.append(edges[j][2])
                j += 1
            data = bits_to_u32(data_bits)
            j = next_edge(edges, j, data_edge)
            if j is None:
                break
            parity = edges[j][2]
            data_ss = edges[data_indices[0]][0]
            data_es = edges[data_indices[-1]][0]
            j += 1

        name = REQ_NAMES.get((ap, rnw, addr), f"{'AP' if ap else 'DP'} {addr:x}")
        records.append({
            "req_sample": edges[req_indices[0]][0],
            "req": f"0x{req:02x}",
            "op": ("AP" if ap else "DP") + ("R" if rnw else "W"),
            "addr": f"0x{addr:x}",
            "name": name,
            "ack_sample": edges[ack_indices[0]][0],
            "ack": f"0x{ack:x}",
            "data_sample_start": data_ss,
            "data_sample_end": data_es,
            "data": "" if data is None else f"0x{data:08x}",
            "parity": "" if parity is None else parity,
        })
        i = j
    return records


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("sr")
    parser.add_argument("--clk-bit", type=int, default=6)
    parser.add_argument("--dio-bit", type=int, default=7)
    parser.add_argument("--min-width", type=int, default=50)
    parser.add_argument("--csv")
    parser.add_argument("--limit", type=int, default=80)
    args = parser.parse_args()

    _, units = load_sr(args.sr)
    edges = edge_stream(units, args.clk_bit, args.dio_bit, args.min_width)
    rows = decode(edges)
    if args.csv:
        with open(args.csv, "w", newline="") as f:
            writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()) if rows else [])
            if rows:
                writer.writeheader()
                writer.writerows(rows)
    for n, row in enumerate(rows[:args.limit]):
        print(
            f"{n:03d} {row['req_sample']} {row['op']} {row['name']} "
            f"ack={row['ack']} data={row['data']} data_samples={row['data_sample_start']}-{row['data_sample_end']}"
        )


if __name__ == "__main__":
    main()
