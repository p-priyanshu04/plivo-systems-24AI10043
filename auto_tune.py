import subprocess
import re
import argparse

def test_delay(profile, delay):
    print(f"Testing {profile} at {delay}ms... ", end="", flush=True)
    
    cmd = ["python3", "run.py", "--profile", profile, "--delay_ms", str(delay)]
    
    try:
        # We need to run python3 under wsl on Windows, or just natively if running in WSL.
        # Since this script might be run inside WSL, we'll just use python3.
        # But wait, we should probably run `python3 run.py` natively.
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        
        # Parse the result
        if "RESULT               : VALID" in result.stdout:
            miss_match = re.search(r"deadline misses\s+:\s+\d+\s+\(([\d.]+)%\)", result.stdout)
            overhead_match = re.search(r"bandwidth overhead\s+:\s+([\d.]+)x", result.stdout)
            
            if miss_match and overhead_match:
                miss_rate = float(miss_match.group(1))
                overhead = float(overhead_match.group(1))
                print(f"VALID (Misses: {miss_rate}%, Overhead: {overhead}x)")
                return True
        print("INVALID")
        return False
    except subprocess.TimeoutExpired:
        print("TIMEOUT")
        return False
    except Exception as e:
        print(f"ERROR: {e}")
        return False

def binary_search_delay(profile, low, high):
    print(f"\n--- Auto-Tuning Playout Delay for {profile} ---")
    best_valid = high
    
    # Verify upper bound works
    if not test_delay(profile, high):
        print(f"WARNING: Upper bound {high}ms is INVALID! The network is too hostile or implementation is flawed.")
        return None

    while low <= high:
        mid = (low + high) // 2
        if test_delay(profile, mid):
            best_valid = mid
            high = mid - 1 # Try to find a tighter lower bound
        else:
            low = mid + 1
            
    print(f"\n=> 🏆 OPTIMAL MINIMUM DELAY FOR {profile}: {best_valid}ms")
    return best_valid

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Auto-Tuner for HARQ Playout Delay")
    parser.add_argument("--profile", type=str, default="profiles/A.json", help="Network profile to test")
    parser.add_argument("--min", type=int, default=20, help="Minimum delay to test")
    parser.add_argument("--max", type=int, default=120, help="Maximum delay to test")
    
    args = parser.parse_args()
    binary_search_delay(args.profile, args.min, args.max)
