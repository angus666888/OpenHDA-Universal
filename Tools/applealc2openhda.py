#!/usr/bin/env python3
"""applealc2openhda.py - Convert AppleALC codec resources (layout*.xml[.zlib],
Platforms*.xml[.zlib], PinConfigs.kext/Contents/Info.plist) into OpenHDA
JSON profiles and/or OpenHDA/Generated/CodecProfiles.inc.

Examples:
  # 1. List available layouts for a codec in an AppleALC checkout
  python3 applealc2openhda.py --applealc /path/to/AppleALC/Resources --codec ALC257 --list

  # 2. Convert ALC257 layout-id 11 into an OpenHDA JSON profile
  python3 applealc2openhda.py --applealc /path/to/AppleALC/Resources --codec ALC257 --layout 11 -o alc257_l11.json

  # 3. Convert directly into OpenHDA-Universal/OpenHDA/Generated/CodecProfiles.inc
  python3 applealc2openhda.py --applealc /path/to/AppleALC/Resources --codec ALC295 --layout 28 --subsys 0x00000000 --inc-out OpenHDA/Generated/CodecProfiles.inc

  # 4. Standalone files mode (no full AppleALC repo needed)
  python3 applealc2openhda.py --layout-xml layout11.xml.zlib --platforms-xml Platforms.xml.zlib --pinconfigs PinConfigs.Info.plist --layout 11 -o profile.json
"""

import argparse
import glob
import json
import os
import plistlib
import re
import struct
import sys
import zlib
from typing import Any, Dict, List, Optional, Tuple


# Intel HDA Pin Default helpers
def pin_connectivity(cfg: int) -> int:
    return (cfg >> 30) & 0x3  # 0=Jack, 1=NoConn, 2=Fixed, 3=Both


def pin_location_gross(cfg: int) -> int:
    return (cfg >> 28) & 0x3  # 0=Ext, 1=Int, 2=Sep, 3=Other


def pin_default_device(cfg: int) -> int:
    return (cfg >> 20) & 0xF  # 0=LineOut, 1=Speaker, 2=HP Out, 0xA=Mic In


def load_plist_maybe_zlib(path: str) -> Any:
    with open(path, "rb") as f:
        raw = f.read()
    if path.lower().endswith(".zlib"):
        raw = zlib.decompress(raw)
    else:
        # Also auto-detect zlib header (0x78 0x9C / 0x78 0xDA / 0x78 0x01)
        if len(raw) >= 2 and raw[0] == 0x78 and raw[1] in (0x01, 0x5E, 0x9C, 0xDA):
            try:
                raw = zlib.decompress(raw)
            except zlib.error:
                pass
    return plistlib.loads(raw)


def parse_hex_or_int(val: str) -> int:
    val = val.strip()
    return int(val, 16) if val.lower().startswith("0x") else int(val, 10)


def decode_config_data(blob: bytes) -> List[Tuple[int, int, int, int]]:
    """Decode AppleALC ConfigData / WakeConfigData into list of (cad, nid, verb, param)."""
    verbs: List[Tuple[int, int, int, int]] = []
    usable = (len(blob) // 4) * 4
    for off in range(0, usable, 4):
        word = struct.unpack(">I", blob[off : off + 4])[0]
        if word == 0:
            continue
        cad = (word >> 28) & 0xF
        nid = (word >> 20) & 0xFF
        # Intel HDA 32-bit verb format:
        # - 4-bit verb + 16-bit payload (verbs 0x2, 0x3, 0x4, 0x5, 0xA, 0xB, 0xC, 0xD, 0xE)
        # - 12-bit verb + 8-bit payload (verbs 0x7xx, 0xFxx)
        top_nibble = (word >> 16) & 0xF
        if top_nibble in (0x7, 0xF):
            verb = (word >> 8) & 0xFFF
            param = word & 0xFF
        else:
            verb = top_nibble << 8
            param = word & 0xFFFF
        verbs.append((cad, nid, verb, param))
    return verbs


def reconstruct_pin_defaults(verbs: List[Tuple[int, int, int, int]]) -> Tuple[Dict[int, int], Dict[int, bool], Dict[int, int]]:
    """Reconstruct PinDefault (0x71C..0x71F), EAPD (0x70C), and PinCtl (0x707) per NID."""
    pin_bytes: Dict[int, List[Optional[int]]] = {}
    eapd_map: Dict[int, bool] = {}
    pinctl_map: Dict[int, int] = {}

    for _, nid, verb, param in verbs:
        if 0x71C <= verb <= 0x71F:
            arr = pin_bytes.setdefault(nid, [None, None, None, None])
            arr[verb - 0x71C] = param & 0xFF
        elif verb == 0x70C:
            eapd_map[nid] = bool(param & 0x02)
        elif verb == 0x707:
            pinctl_map[nid] = param & 0xFF

    pin_defaults: Dict[int, int] = {}
    for nid, b in pin_bytes.items():
        b0 = b[0] if b[0] is not None else 0
        b1 = b[1] if b[1] is not None else 0
        b2 = b[2] if b[2] is not None else 0
        b3 = b[3] if b[3] is not None else 0
        pin_defaults[nid] = (b3 << 24) | (b2 << 16) | (b1 << 8) | b0
    return pin_defaults, eapd_map, pinctl_map


def extract_init_verbs(verbs: List[Tuple[int, int, int, int]], keep_pin_defaults: bool = False) -> List[Dict[str, int]]:
    """Extract COEF / vendor / EAPD / pin-control verbs for OpenHDA initVerbs."""
    out: List[Dict[str, int]] = []
    for _, nid, verb, param in verbs:
        if not keep_pin_defaults and (0x71C <= verb <= 0x71F):
            continue
        # Skip redundant pin power state or reset verbs; keep COEF (0x500/0x400), EAPD (0x70C),
        # PinCtl (0x707), GPIO/VREF/vendor verbs
        out.append({"nid": nid, "verb": verb, "param": param})
    return out


def flatten_pathmap_chains(pathmap_obj: Any) -> List[List[Dict[str, Any]]]:
    """Extract linear node chains from AppleHDA Platforms.xml PathMap nested arrays."""
    chains: List[List[Dict[str, Any]]] = []

    def walk(node: Any) -> None:
        if isinstance(node, list):
            if node and all(isinstance(x, dict) and "NodeID" in x for x in node):
                chains.append(node)
            else:
                for item in node:
                    walk(item)

    walk(pathmap_obj)
    return chains


def classify_pins(pin_defaults: Dict[int, int]) -> Dict[str, int]:
    """Classify Speaker, Headphone, InternalMic, ExternalMic NIDs from PinDefaults."""
    roles: Dict[str, int] = {}
    line_out_fallback: Optional[int] = None

    for nid in sorted(pin_defaults.keys()):
        cfg = pin_defaults[nid]
        if pin_connectivity(cfg) == 1:  # [N/A]
            continue
        dev = pin_default_device(cfg)
        loc = pin_location_gross(cfg)
        if dev == 1 and "speaker" not in roles:
            roles["speaker"] = nid
        elif dev == 2 and "headphone" not in roles:
            roles["headphone"] = nid
        elif dev == 0 and line_out_fallback is None:
            line_out_fallback = nid
        elif dev == 0xA:
            if loc == 1 and "internalMic" not in roles:
                roles["internalMic"] = nid
            elif "externalMic" not in roles:
                roles["externalMic"] = nid

    if "speaker" not in roles and line_out_fallback is not None:
        roles["speaker"] = line_out_fallback
    return roles


def find_codec_dir(resources_dir: str, codec_query: str) -> str:
    exact = os.path.join(resources_dir, codec_query)
    if os.path.isdir(exact):
        return exact
    q_lower = codec_query.lower()
    for entry in sorted(os.listdir(resources_dir)):
        full = os.path.join(resources_dir, entry)
        if os.path.isdir(full) and q_lower in entry.lower():
            return full
    raise FileNotFoundError(f"Codec directory matching '{codec_query}' not found in {resources_dir}")


def select_file_entry(entries: List[dict], layout_id: int) -> Optional[str]:
    for e in entries:
        if int(e.get("Id", -1)) == layout_id:
            return e.get("Path")
    return None


def find_pinconfig_entry(pinconfigs_plist: str, codec_ids: List[int], layout_id: int) -> Optional[dict]:
    plist = load_plist_maybe_zlib(pinconfigs_plist)
    items = (
        plist.get("IOKitPersonalities", {})
        .get("as.vit9696.AppleALC", {})
        .get("HDAConfigDefault", [])
    )
    for item in items:
        cid = int(item.get("CodecID", 0))
        lid = int(item.get("LayoutID", -1))
        if lid == layout_id and (not codec_ids or cid in codec_ids):
            return item
    # Fallback: match LayoutID only if CodecID list wasn't matched
    for item in items:
        if int(item.get("LayoutID", -1)) == layout_id:
            return item
    return None


def parse_codec_dump_amps(dump_path: str) -> Dict[str, Any]:
    """Optional helper: extract exact Amp caps & PCM masks from a Linux codec#0.txt."""
    with open(dump_path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    info: Dict[str, Any] = {"nodes": {}, "outRates": 0x0060, "outBits": 0x000E, "inRates": 0x0060, "inBits": 0x000E}
    cur_nid: Optional[int] = None
    for raw in text.splitlines():
        line = raw.strip()
        m = re.match(r"^Node 0x([0-9a-fA-F]+)", line)
        if m:
            cur_nid = int(m.group(1), 16)
            info["nodes"][cur_nid] = {}
            continue
        if cur_nid is None:
            continue
        m = re.match(r"^Amp-Out caps:\s*ofs=0x([0-9a-fA-F]+),\s*nsteps=0x([0-9a-fA-F]+),\s*stepsize=0x([0-9a-fA-F]+),\s*mute=(\d+)", line)
        if m:
            info["nodes"][cur_nid]["ampOut"] = {
                "offset": int(m.group(1), 16),
                "nsteps": int(m.group(2), 16),
                "stepSize": int(m.group(3), 16),
                "canMute": bool(int(m.group(4))),
            }
        m = re.match(r"^Amp-In caps:\s*ofs=0x([0-9a-fA-F]+),\s*nsteps=0x([0-9a-fA-F]+),\s*stepsize=0x([0-9a-fA-F]+),\s*mute=(\d+)", line)
        if m:
            info["nodes"][cur_nid]["ampIn"] = {
                "offset": int(m.group(1), 16),
                "nsteps": int(m.group(2), 16),
                "stepSize": int(m.group(3), 16),
                "canMute": bool(int(m.group(4))),
            }
    return info


def build_openhda_profile(
    codec_name: str,
    vendor_id: int,
    subsystem_id: int,
    layout_id: int,
    layout_plist: Optional[dict],
    platforms_plist: Optional[dict],
    pinconfig_entry: Optional[dict],
    dump_amps: Optional[Dict[str, Any]] = None,
    keep_pin_verbs: bool = False,
) -> dict:
    decoded_verbs: List[Tuple[int, int, int, int]] = []
    if pinconfig_entry and "ConfigData" in pinconfig_entry:
        decoded_verbs = decode_config_data(pinconfig_entry["ConfigData"])

    pin_defaults, eapd_map, pinctl_map = reconstruct_pin_defaults(decoded_verbs)
    roles = classify_pins(pin_defaults)

    # Resolve PathMap chains from Platforms.xml using PathMapID from layout.xml
    pathmap_id: Optional[int] = None
    if layout_plist:
        refs = layout_plist.get("PathMapRef", [])
        if refs:
            pathmap_id = int(refs[0].get("PathMapID", layout_id))
            if not vendor_id and refs[0].get("CodecID"):
                vendor_id = int(refs[0]["CodecID"][0])

    chains: List[List[Dict[str, Any]]] = []
    if platforms_plist:
        for pm in platforms_plist.get("PathMaps", []):
            if pathmap_id is None or int(pm.get("PathMapID", -1)) == pathmap_id:
                chains = flatten_pathmap_chains(pm.get("PathMap", []))
                break

    # Match chains to roles
    # Output chain: usually [Pin, ..., DAC] or [DAC, ..., Pin]
    # Input chain:  usually [ADC, (Mixer/Sel), Pin] or [Pin, (Mixer/Sel), ADC]
    spk_dac, spk_pin = 0, roles.get("speaker", 0)
    hp_dac, hp_pin = 0, roles.get("headphone", 0)
    imic_adc, imic_mix, imic_pin = 0, 0, roles.get("internalMic", 0)
    emic_adc, emic_mix, emic_pin = 0, 0, roles.get("externalMic", 0)

    for ch in chains:
        nids = [int(x["NodeID"]) for x in ch]
        if len(nids) < 2:
            continue
        first, last = nids[0], nids[-1]
        mid = nids[1] if len(nids) >= 3 else 0

        if spk_pin and (first == spk_pin or last == spk_pin):
            spk_dac = last if first == spk_pin else first
        elif hp_pin and (first == hp_pin or last == hp_pin):
            hp_dac = last if first == hp_pin else first
        elif imic_pin and (first == imic_pin or last == imic_pin):
            imic_adc = last if first == imic_pin else first
            imic_mix = mid
        elif emic_pin and (first == emic_pin or last == emic_pin):
            emic_adc = last if first == emic_pin else first
            emic_mix = mid
        else:
            # Heuristic fallback when PinConfigs wasn't provided:
            # Check Amp.PublishVolume (usually Output DAC) vs Boost (usually Input Pin)
            has_pub_vol = any(isinstance(x.get("Amp"), dict) and x["Amp"].get("PublishVolume") for x in ch)
            has_boost = any("Boost" in x for x in ch)
            if has_pub_vol and not spk_pin:
                spk_pin, spk_dac = first, last
            elif has_pub_vol and not hp_pin:
                hp_pin, hp_dac = first, last
            elif has_boost and not imic_pin:
                imic_adc, imic_mix, imic_pin = first, mid, last
            elif has_boost and not emic_pin:
                emic_adc, emic_mix, emic_pin = first, mid, last

    def default_out_amp(dac_nid: int) -> dict:
        if dump_amps and dac_nid in dump_amps["nodes"] and "ampOut" in dump_amps["nodes"][dac_nid]:
            return dump_amps["nodes"][dac_nid]["ampOut"]
        return {"offset": 87, "nsteps": 87, "stepSize": 2, "canMute": False}

    def default_in_amp(adc_nid: int) -> dict:
        if dump_amps and adc_nid in dump_amps["nodes"] and "ampIn" in dump_amps["nodes"][adc_nid]:
            return dump_amps["nodes"][adc_nid]["ampIn"]
        return {"offset": 23, "nsteps": 63, "stepSize": 2, "canMute": True}

    init_verbs = extract_init_verbs(decoded_verbs, keep_pin_defaults=keep_pin_verbs)
    comment = pinconfig_entry.get("Comment", "") if pinconfig_entry else ""
    display_name = f"{codec_name} (AppleALC L{layout_id})" if not comment else f"{codec_name} - {comment}"

    return {
        "name": display_name,
        "comment": comment,
        "vendorId": vendor_id,
        "subsystemId": subsystem_id,
        "layoutId": layout_id,
        "afgNid": 1,
        "output": {
            "speaker": {
                "dacNid": spk_dac,
                "pinNid": spk_pin,
                "connIndex": 0,
                "pinCtl": pinctl_map.get(spk_pin, 0x40),
                "useEapd": eapd_map.get(spk_pin, True if spk_pin else False),
                "pinHasMute": True,
                "amp": default_out_amp(spk_dac),
            },
            "headphone": {
                "dacNid": hp_dac,
                "pinNid": hp_pin,
                "connIndex": 1 if (hp_dac and hp_dac != spk_dac) else 0,
                "pinCtl": pinctl_map.get(hp_pin, 0xC0),
                "useEapd": eapd_map.get(hp_pin, True if hp_pin else False),
                "pinHasMute": True,
                "unsolTag": 1 if hp_pin else 0,
                "amp": default_out_amp(hp_dac),
            },
            "pcmRatesMask": dump_amps["outRates"] if dump_amps else 0x0060,
            "pcmBitsMask": dump_amps["outBits"] if dump_amps else 0x000E,
        },
        "input": {
            "internalMic": {
                "adcNid": imic_adc,
                "mixerNid": imic_mix,
                "pinNid": imic_pin,
                "connIndex": 0,
                "pinCtl": pinctl_map.get(imic_pin, 0x20),
                "amp": default_in_amp(imic_adc),
                "adcConnIndex": 0,
            },
            "externalMic": {
                "adcNid": emic_adc,
                "mixerNid": emic_mix,
                "pinNid": emic_pin,
                "connIndex": 0,
                "pinCtl": pinctl_map.get(emic_pin, 0x24),
                "unsolTag": 2 if emic_pin else 0,
                "amp": default_in_amp(emic_adc),
                "adcConnIndex": 0,
            },
            "pcmRatesMask": dump_amps["inRates"] if dump_amps else 0x0560,
            "pcmBitsMask": dump_amps["inBits"] if dump_amps else 0x000E,
        },
        "initVerbs": init_verbs,
    }


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Convert AppleALC codec layout/Platforms/PinConfigs into OpenHDA JSON profiles."
    )
    ap.add_argument("--applealc", help="Path to AppleALC/Resources directory")
    ap.add_argument("--codec", help="Codec folder name inside AppleALC/Resources (e.g. ALC257, ALC295)")
    ap.add_argument("--layout", type=int, help="Target AppleALC LayoutID (e.g. 11)")
    ap.add_argument("--list", action="store_true", help="List available layouts for --codec and exit")
    ap.add_argument("--all", action="store_true", help="Batch-convert ALL codecs and layouts in --applealc Resources")
    ap.add_argument("--layout-xml", help="Explicit path to layoutXX.xml or .xml.zlib")
    ap.add_argument("--platforms-xml", help="Explicit path to PlatformsXX.xml or .xml.zlib")
    ap.add_argument("--pinconfigs", help="Explicit path to PinConfigs.kext/Contents/Info.plist")
    ap.add_argument("--codec-dump", help="Optional Linux codec#0.txt to populate exact Amp caps")
    ap.add_argument("--subsys", default="0x00000000", help="Target PCI/Codec Subsystem ID (default: 0x00000000 wildcard)")
    ap.add_argument("--vendor-id", default=None, help="Override Codec Vendor ID (e.g. 0x10EC0257)")
    ap.add_argument("--keep-pin-verbs", action="store_true", help="Include 0x71C..0x71F PinDefault verbs in initVerbs")
    ap.add_argument("-o", "--output", default=None, help="Output OpenHDA JSON profile path")
    ap.add_argument("--out-dir", default=None, help="Output directory for --all batch mode (e.g. Tools/profiles)")
    ap.add_argument("--inc-out", default=None, help="Optional: also emit CodecProfiles.inc via sibling codec2kext.py")
    args = ap.parse_args()

    codec_name = args.codec or "AppleALC Codec"
    vendor_ids: List[int] = []
    layout_path = args.layout_xml
    platforms_path = args.platforms_xml
    pinconfigs_path = args.pinconfigs

    if args.all:
        if not args.applealc:
            ap.error("--applealc is required with --all")
        out_dir = args.out_dir or os.path.join(os.path.dirname(os.path.abspath(__file__)), "profiles")
        os.makedirs(out_dir, exist_ok=True)
        pin_plist_path = args.pinconfigs or os.path.join(args.applealc, "PinConfigs.kext", "Contents", "Info.plist")
        pin_cache: Dict[Tuple[int, int], dict] = {}
        if os.path.isfile(pin_plist_path):
            pl = load_plist_maybe_zlib(pin_plist_path)
            for item in pl.get("IOKitPersonalities", {}).get("as.vit9696.AppleALC", {}).get("HDAConfigDefault", []):
                pin_cache[(int(item.get("CodecID", 0)), int(item.get("LayoutID", -1)))] = item
        count = 0
        for entry in sorted(os.listdir(args.applealc)):
            cdir = os.path.join(args.applealc, entry)
            info_p = os.path.join(cdir, "Info.plist")
            if not os.path.isdir(cdir) or not os.path.isfile(info_p):
                continue
            try:
                cinfo = load_plist_maybe_zlib(info_p)
            except Exception:
                continue
            cname = f"{cinfo.get('Vendor', '')} {cinfo.get('CodecName', entry)}".strip()
            raw_cids = cinfo.get("CodecID", [])
            cids = [raw_cids] if isinstance(raw_cids, int) else [int(x) for x in raw_cids]
            vid = cids[0] if cids else 0
            fsec = cinfo.get("Files", {})
            layouts = fsec.get("Layouts", [])
            platforms = fsec.get("Platforms", [])
            for l in layouts:
                lid = int(l.get("Id", -1))
                l_rel = l.get("Path")
                if lid < 0 or not l_rel or not os.path.isfile(os.path.join(cdir, l_rel)):
                    continue
                p_rel = select_file_entry(platforms, lid) or (platforms[0].get("Path") if platforms else None)
                l_pl = load_plist_maybe_zlib(os.path.join(cdir, l_rel))
                p_pl = load_plist_maybe_zlib(os.path.join(cdir, p_rel)) if (p_rel and os.path.isfile(os.path.join(cdir, p_rel))) else None
                pc = pin_cache.get((vid, lid))
                prof = build_openhda_profile(cname, vid, 0, lid, l_pl, p_pl, pc, None, args.keep_pin_verbs)
                slug = re.sub(r"[^a-zA-Z0-9]+", "_", cname).strip("_").lower()
                jout = os.path.join(out_dir, f"{slug}_layout{lid}.json")
                with open(jout, "w", encoding="utf-8") as jf:
                    json.dump(prof, jf, indent=2)
                count += 1
        print(f"[applealc2openhda] batch-converted {count} layout(s) -> {out_dir}")
        if args.inc_out:
            c2k = os.path.join(os.path.dirname(os.path.abspath(__file__)), "codec2kext.py")
            if os.path.isfile(c2k):
                import subprocess
                jfiles = sorted(glob.glob(os.path.join(out_dir, "*.json")))
                subprocess.check_call([sys.executable, c2k, *jfiles, "--merge", "-o", args.inc_out])
        return 0

    if args.applealc:
        if not args.codec:
            ap.error("--codec is required when using --applealc")
        cdir = find_codec_dir(args.applealc, args.codec)
        codec_info = load_plist_maybe_zlib(os.path.join(cdir, "Info.plist"))
        codec_name = f"{codec_info.get('Vendor', '')} {codec_info.get('CodecName', args.codec)}".strip()
        raw_cids = codec_info.get("CodecID", [])
        if isinstance(raw_cids, int):
            vendor_ids = [raw_cids]
        elif isinstance(raw_cids, list):
            vendor_ids = [int(x) for x in raw_cids]

        files_sec = codec_info.get("Files", {})
        layouts = files_sec.get("Layouts", [])
        platforms = files_sec.get("Platforms", [])

        if args.list or args.layout is None:
            print(f"[applealc2openhda] {codec_name} (CodecIDs: {[hex(x) for x in vendor_ids]})")
            for l in layouts:
                print(f"  LayoutID {int(l.get('Id', -1)):>3d} : {l.get('Path', '')}  ({l.get('Comment', '')})")
            return 0

        l_rel = select_file_entry(layouts, args.layout)
        p_rel = select_file_entry(platforms, args.layout) or (platforms[0].get("Path") if platforms else None)
        if l_rel and not layout_path:
            layout_path = os.path.join(cdir, l_rel)
        if p_rel and not platforms_path:
            platforms_path = os.path.join(cdir, p_rel)
        if not pinconfigs_path:
            candidate = os.path.join(args.applealc, "PinConfigs.kext", "Contents", "Info.plist")
            if os.path.isfile(candidate):
                pinconfigs_path = candidate

    if args.layout is None:
        ap.error("--layout is required unless --list is used")

    layout_plist = load_plist_maybe_zlib(layout_path) if layout_path else None
    platforms_plist = load_plist_maybe_zlib(platforms_path) if platforms_path else None
    pinconfig_entry = find_pinconfig_entry(pinconfigs_path, vendor_ids, args.layout) if pinconfigs_path else None
    dump_amps = parse_codec_dump_amps(args.codec_dump) if args.codec_dump else None

    if args.vendor_id:
        vid = parse_hex_or_int(args.vendor_id)
    elif pinconfig_entry and pinconfig_entry.get("CodecID"):
        vid = int(pinconfig_entry["CodecID"])
    elif vendor_ids:
        vid = vendor_ids[0]
    else:
        vid = 0

    subsys = parse_hex_or_int(args.subsys)
    profile = build_openhda_profile(
        codec_name=codec_name,
        vendor_id=vid,
        subsystem_id=subsys,
        layout_id=args.layout,
        layout_plist=layout_plist,
        platforms_plist=platforms_plist,
        pinconfig_entry=pinconfig_entry,
        dump_amps=dump_amps,
        keep_pin_verbs=args.keep_pin_verbs,
    )

    out_json = args.output
    if not out_json:
        slug = re.sub(r"[^a-zA-Z0-9]+", "_", codec_name).strip("_").lower()
        out_json = f"{slug}_layout{args.layout}.json"

    with open(out_json, "w", encoding="utf-8") as f:
        json.dump(profile, f, indent=2)

    spk = profile["output"]["speaker"]
    hp = profile["output"]["headphone"]
    imic = profile["input"]["internalMic"]
    emic = profile["input"]["externalMic"]
    print(f"[applealc2openhda] {profile['name']}  Vendor=0x{profile['vendorId']:08X}  Subsys=0x{profile['subsystemId']:08X}")
    print(f"  Speaker     : DAC 0x{spk['dacNid']:02X} -> Pin 0x{spk['pinNid']:02X} (EAPD={spk['useEapd']})")
    print(f"  Headphone   : DAC 0x{hp['dacNid']:02X} -> Pin 0x{hp['pinNid']:02X} (EAPD={hp['useEapd']})")
    print(f"  InternalMic : Pin 0x{imic['pinNid']:02X} -> Mix 0x{imic['mixerNid']:02X} -> ADC 0x{imic['adcNid']:02X}")
    print(f"  ExternalMic : Pin 0x{emic['pinNid']:02X} -> Mix 0x{emic['mixerNid']:02X} -> ADC 0x{emic['adcNid']:02X}")
    print(f"  InitVerbs   : {len(profile['initVerbs'])} verb(s) extracted")
    print(f"[applealc2openhda] wrote JSON -> {out_json}")

    if args.inc_out:
        here = os.path.dirname(os.path.abspath(__file__))
        c2k = os.path.join(here, "codec2kext.py")
        if os.path.isfile(c2k):
            import subprocess
            subprocess.check_call([sys.executable, c2k, out_json, "--merge", "-o", args.inc_out])
        else:
            print(f"[applealc2openhda] Note: sibling codec2kext.py not found at {c2k}; run codec2kext.py {out_json} --merge manually.")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
