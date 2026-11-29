#!/usr/bin/env python3
import argparse
import ctypes
import json
import platform
import subprocess
import sys
from pathlib import Path

DEFAULT_BASELINE = Path( __file__ ).with_name( "bench_baseline.json" )

NVIDIA_SMI_FIELDS = {
    "name": "name",
    "driver": "driver_version",
    "pstate": "pstate",
    "power_draw_w": "power.draw",
    "power_limit_w": "enforced.power.limit",
    "power_default_limit_w": "power.default_limit",
    "power_max_limit_w": "power.max_limit",
    "temperature_c": "temperature.gpu",
    "clock_sm_mhz": "clocks.sm",
    "clock_mem_mhz": "clocks.mem",
    "clock_sm_max_mhz": "clocks.max.sm",
    "throttle_reasons": "clocks_throttle_reasons.active",
    "display_active": "display_active",
}

THROTTLE_REASONS = {
    0x1: "gpu_idle",
    0x2: "applications_clocks_setting",
    0x4: "sw_power_cap",
    0x8: "hw_slowdown",
    0x10: "sync_boost",
    0x20: "sw_thermal_slowdown",
    0x40: "hw_thermal_slowdown",
    0x80: "hw_power_brake_slowdown",
    0x100: "display_clock_setting",
}
BENIGN_THROTTLE_REASONS = { "gpu_idle", "applications_clocks_setting", "display_clock_setting" }
WARNING_THROTTLE_REASONS = { "sw_power_cap" }

WINDOWS_POWER_MODES = {
    "00000000-0000-0000-0000-000000000000": "balanced",
    "961cc777-2547-4f9d-8174-7d86181b8a7a": "best_power_efficiency",
    "ded574b5-45a0-4f42-8737-46345c09c238": "best_performance",
}

EXACT_KEYS = [
    "os",
    "ac_power",
    "power_plan",
    "power_mode",
    "gpu.name",
    "gpu.driver",
    "gpu.display_active",
]
POWER_LIMIT_TOLERANCE = 0.02
POWER_LIMIT_KEYS = [ "gpu.power_default_limit_w", "gpu.power_max_limit_w" ]
TEMPERATURE_WARN_DELTA_C = 10.0


def run( cmd ):
    try:
        result = subprocess.run( cmd, capture_output=True, text=True, timeout=10 )
    except ( OSError, subprocess.TimeoutExpired ):
        return None
    if result.returncode != 0:
        return None
    return result.stdout.strip( )


def parse_number( value ):
    try:
        return float( value )
    except ( TypeError, ValueError ):
        return value


def ac_power_windows( ):
    class SystemPowerStatus( ctypes.Structure ):
        _fields_ = [
            ( "ACLineStatus", ctypes.c_ubyte ),
            ( "BatteryFlag", ctypes.c_ubyte ),
            ( "BatteryLifePercent", ctypes.c_ubyte ),
            ( "SystemStatusFlag", ctypes.c_ubyte ),
            ( "BatteryLifeTime", ctypes.c_ulong ),
            ( "BatteryFullLifeTime", ctypes.c_ulong ),
        ]

    status = SystemPowerStatus( )
    if not ctypes.windll.kernel32.GetSystemPowerStatus( ctypes.byref( status ) ):
        return None
    return { 0: False, 1: True }.get( status.ACLineStatus )


def ac_power_linux( ):
    supplies = Path( "/sys/class/power_supply" )
    if not supplies.exists( ):
        return None
    for supply in supplies.iterdir( ):
        kind = supply / "type"
        online = supply / "online"
        if kind.exists( ) and online.exists( ) and kind.read_text( ).strip( ) == "Mains":
            return online.read_text( ).strip( ) == "1"
    return None


def ac_power_macos( ):
    output = run( [ "pmset", "-g", "batt" ] )
    if output is None:
        return None
    return "AC Power" in output


def power_plan_windows( ):
    output = run( [ "powercfg", "/getactivescheme" ] )
    if output is None:
        return None
    if "(" in output and output.endswith( ")" ):
        return output[ output.rindex( "(" ) + 1 : -1 ]
    return output


def power_mode_windows( ac_power ):
    try:
        import winreg
    except ImportError:
        return None

    value_name = "ActiveOverlayAcPowerScheme" if ac_power is not False else "ActiveOverlayDcPowerScheme"
    try:
        with winreg.OpenKey(
            winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes"
        ) as key:
            guid, _ = winreg.QueryValueEx( key, value_name )
    except OSError:
        return None
    guid = str( guid ).lower( )
    return WINDOWS_POWER_MODES.get( guid, guid )


def power_plan_linux( ):
    return run( [ "powerprofilesctl", "get" ] )


def power_plan_macos( ):
    output = run( [ "pmset", "-g" ] )
    if output is None:
        return None
    for line in output.splitlines( ):
        parts = line.split( )
        if len( parts ) >= 2 and parts[0] in ( "lowpowermode", "powermode" ):
            return f"{parts[0]}={parts[1]}"
    return None


def query_nvidia_smi( fields ):
    output = run(
        [ "nvidia-smi", f"--query-gpu={','.join( fields )}", "--format=csv,noheader,nounits" ]
    )
    if output is None:
        return None
    return [ [ value.strip( ) for value in line.split( "," ) ] for line in output.splitlines( ) ]


def decode_throttle_reasons( value ):
    try:
        mask = int( value, 16 )
    except ( TypeError, ValueError ):
        return value
    return sorted( name for bit, name in THROTTLE_REASONS.items( ) if mask & bit )


def nvidia_gpus( ):
    keys = list( NVIDIA_SMI_FIELDS )
    rows = query_nvidia_smi( [ NVIDIA_SMI_FIELDS[key] for key in keys ] )

    if rows is None:
        per_field = { }
        for key in keys:
            field_rows = query_nvidia_smi( [ NVIDIA_SMI_FIELDS[key] ] )
            if field_rows is not None:
                per_field[key] = [ row[0] for row in field_rows ]
        if not per_field:
            return None
        gpu_count = max( len( values ) for values in per_field.values( ) )
        rows = [
            [ per_field.get( key, [ None ] * gpu_count )[i] for key in keys ]
            for i in range( gpu_count )
        ]

    gpus = [ ]
    for row in rows:
        gpu = { }
        for key, value in zip( keys, row ):
            if value in ( None, "[N/A]", "[Not Supported]" ):
                gpu[key] = None
            elif key == "throttle_reasons":
                gpu[key] = decode_throttle_reasons( value )
            elif key in ( "name", "driver", "pstate", "display_active" ):
                gpu[key] = value
            else:
                gpu[key] = parse_number( value )
        gpus.append( gpu )
    return gpus


def snapshot( gpu_index ):
    system = platform.system( )

    if system == "Windows":
        ac_power = ac_power_windows( )
        power_plan = power_plan_windows( )
        power_mode = power_mode_windows( ac_power )
    elif system == "Linux":
        ac_power = ac_power_linux( )
        power_plan = power_plan_linux( )
        power_mode = None
    elif system == "Darwin":
        ac_power = ac_power_macos( )
        power_plan = power_plan_macos( )
        power_mode = None
    else:
        ac_power = power_plan = power_mode = None

    gpus = nvidia_gpus( )
    gpu = None
    if gpus:
        gpu = gpus[ min( gpu_index, len( gpus ) - 1 ) ]

    return {
        "os": f"{system} {platform.release( )}",
        "machine": platform.node( ),
        "cpu": platform.processor( ) or platform.machine( ),
        "ac_power": ac_power,
        "power_plan": power_plan,
        "power_mode": power_mode,
        "gpu": gpu,
    }


def lookup( state, dotted_key ):
    value = state
    for part in dotted_key.split( "." ):
        if not isinstance( value, dict ):
            return None
        value = value.get( part )
    return value


def compare( baseline, current ):
    errors = [ ]
    warnings = [ ]

    for key in EXACT_KEYS:
        expected = lookup( baseline, key )
        actual = lookup( current, key )
        if expected != actual:
            errors.append( f"{key}: expected {expected!r}, got {actual!r}" )

    if current.get( "ac_power" ) is False and baseline.get( "ac_power" ) is False:
        errors.append( "ac_power: running on battery" )

    for key in POWER_LIMIT_KEYS:
        expected_limit = lookup( baseline, key )
        actual_limit = lookup( current, key )
        if expected_limit is None and actual_limit is not None:
            errors.append( f"{key}: missing from baseline, re-run `save`" )
        elif isinstance( expected_limit, float ) and isinstance( actual_limit, float ):
            if abs( actual_limit - expected_limit ) > POWER_LIMIT_TOLERANCE * expected_limit:
                errors.append( f"{key}: expected {expected_limit:.1f}, got {actual_limit:.1f}" )
        elif expected_limit != actual_limit:
            errors.append( f"{key}: expected {expected_limit!r}, got {actual_limit!r}" )

    enforced_limit = lookup( current, "gpu.power_limit_w" )
    default_limit = lookup( current, "gpu.power_default_limit_w" )
    max_limit = lookup( current, "gpu.power_max_limit_w" )
    if all( isinstance( value, float ) for value in ( enforced_limit, default_limit, max_limit ) ):
        lower = default_limit * ( 1.0 - POWER_LIMIT_TOLERANCE )
        upper = max_limit * ( 1.0 + POWER_LIMIT_TOLERANCE )
        if not lower <= enforced_limit <= upper:
            warnings.append(
                f"gpu.power_limit_w: enforced {enforced_limit:.1f} is outside the dynamic boost "
                f"range [{default_limit:.1f}, {max_limit:.1f}]"
            )

    expected_max_clock = lookup( baseline, "gpu.clock_sm_max_mhz" )
    actual_max_clock = lookup( current, "gpu.clock_sm_max_mhz" )
    if expected_max_clock != actual_max_clock:
        errors.append(
            f"gpu.clock_sm_max_mhz: expected {expected_max_clock!r}, got {actual_max_clock!r}"
        )

    reasons = lookup( current, "gpu.throttle_reasons" )
    if isinstance( reasons, list ):
        active = set( reasons ) - BENIGN_THROTTLE_REASONS
        warned = sorted( active & WARNING_THROTTLE_REASONS )
        failed = sorted( active - WARNING_THROTTLE_REASONS )
        if warned:
            warnings.append( f"gpu.throttle_reasons: {', '.join( warned )}" )
        if failed:
            errors.append( f"gpu.throttle_reasons: {', '.join( failed )}" )

    expected_temp = lookup( baseline, "gpu.temperature_c" )
    actual_temp = lookup( current, "gpu.temperature_c" )
    if isinstance( expected_temp, float ) and isinstance( actual_temp, float ):
        if actual_temp - expected_temp > TEMPERATURE_WARN_DELTA_C:
            warnings.append(
                f"gpu.temperature_c: {actual_temp:.0f}C vs baseline {expected_temp:.0f}C, "
                "let it cool down"
            )

    for key in EXACT_KEYS + POWER_LIMIT_KEYS + [ "gpu.power_limit_w" ]:
        if lookup( current, key ) is None:
            warnings.append( f"{key}: could not be read on this platform" )

    return errors, warnings


def main( ):
    parser = argparse.ArgumentParser(
        description="Snapshot and verify power/GPU state before benchmarking."
    )
    parser.add_argument( "command", choices=[ "show", "save", "check" ] )
    parser.add_argument( "--baseline", type=Path, default=DEFAULT_BASELINE )
    parser.add_argument( "--gpu", type=int, default=0, help="nvidia-smi GPU index" )
    args = parser.parse_args( )

    current = snapshot( args.gpu )

    if args.command == "show":
        print( json.dumps( current, indent=4 ) )
        return 0

    if args.command == "save":
        args.baseline.write_text( json.dumps( current, indent=4 ) + "\n" )
        print( f"Saved baseline to {args.baseline}" )
        return 0

    if not args.baseline.exists( ):
        print( f"No baseline at {args.baseline}; run `save` first.", file=sys.stderr )
        return 2

    baseline = json.loads( args.baseline.read_text( ) )
    errors, warnings = compare( baseline, current )

    for warning in warnings:
        print( f"WARN  {warning}" )
    for error in errors:
        print( f"FAIL  {error}" )

    if errors:
        return 1

    print( "OK    benchmark state matches baseline" )
    return 0


if __name__ == "__main__":
    sys.exit( main( ) )
