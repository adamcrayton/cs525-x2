#!/usr/bin/env bash

# Each entry is label|host|role.
TARGETS=(
  "boise-state|www.boisestate.edu|handshake" # hosting company, somewhere
  "cdn|example.com|handshake" # content delivery network
  "utah|mirrors.xmission.com|handshake-download" # Salt Lake City, UT
  "california|mirrors.ocf.berkeley.edu|handshake" # Berkeley, CA
  "new-york|mirrors.rit.edu|handshake" # Rochester, NY
  "germany|ftp.fau.de|handshake" # Erlangen, Germany
  "japan|ftp.jaist.ac.jp|handshake-download" # Nomi, Japan
  "expired|expired.badssl.com|badssl"
  "wrong-host|wrong.host.badssl.com|badssl"
  "self-signed|self-signed.badssl.com|badssl"
  "untrusted-root|untrusted-root.badssl.com|badssl"
  "revoked|revoked.badssl.com|badssl"
)

usage()
{
  echo "usage: $0 {laptop|onyx|codespace}" >&2
  exit 1
}

if [ "$#" -ne 1 ]; then
  usage
fi

case "$1" in
  laptop|onyx|codespace) vantage="$1" ;;
  *) usage ;;
esac

outfile="measurements-${vantage}.txt"
exec > >(tee "$outfile") 2>&1

marker()
{
  local label="$1"
  printf '=== %s  %s ===\n' "$label" "$(date -u '+%H:%M:%S')"
}

make
make_status=$?
if [ "$make_status" -ne 0 ]; then
  echo "make failed with status $make_status"
  exit "$make_status"
fi

printf '=== x2 measure.sh  vantage=%s ===\n' "$vantage"
echo "date      $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
echo "hostname  $(hostname 2>/dev/null || cat /proc/sys/kernel/hostname 2>/dev/null)"
echo "uname     $(uname -a 2>/dev/null)"
echo "commit    $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
echo "openssl   $(openssl version 2>/dev/null || echo unavailable)"
echo "curl      $(curl --version 2>/dev/null | sed -n '1p' || echo unavailable)"

echo "ip -4 addr"
if command -v ip >/dev/null 2>&1; then
  ip -4 addr
elif command -v ifconfig >/dev/null 2>&1; then
  ifconfig -a
else
  echo "No IPv4 interface inspection command available"
fi

echo "ip route"
if command -v ip >/dev/null 2>&1; then
  ip route
elif command -v netstat >/dev/null 2>&1; then
  netstat -rn -f inet
else
  echo "No IPv4 route inspection command available"
fi

echo "ip neigh"
if command -v ip >/dev/null 2>&1; then
  ip neigh
elif command -v arp >/dev/null 2>&1; then
  arp -an
else
  echo "No neighbor table inspection command available"
fi

if [ "$vantage" = laptop ]; then
  echo "laptop link"
  case "$(uname -s)" in
    Darwin)
      if command -v system_profiler >/dev/null 2>&1; then
        system_profiler SPAirPortDataType 2>&1
      else
        echo "system_profiler not available"
      fi
      if command -v networksetup >/dev/null 2>&1; then
        networksetup -listallhardwareports 2>&1
      fi
      ;;
    *)
      if grep -qi microsoft /proc/sys/kernel/osrelease 2>/dev/null &&
          command -v powershell.exe >/dev/null 2>&1; then
        powershell.exe -NoProfile -Command 'netsh wlan show interfaces' 2>&1
        echo "Wi-Fi noise: not exposed by netsh wlan show interfaces"
        powershell.exe -NoProfile -Command \
          'Get-NetAdapter -Physical | Format-List Name,InterfaceDescription,Status,LinkSpeed,MediaConnectionState' 2>&1
      else
        default_iface=$(ip route show default 2>/dev/null |
          awk 'NR == 1 { for (i = 1; i <= NF; i++) if ($i == "dev") print $(i + 1) }')
        if [ -n "$default_iface" ] && command -v iw >/dev/null 2>&1 &&
            iw dev "$default_iface" info >/dev/null 2>&1; then
          iw dev "$default_iface" info 2>&1
          iw dev "$default_iface" link 2>&1
          iw dev "$default_iface" survey dump 2>&1
        elif [ -n "$default_iface" ] && command -v ethtool >/dev/null 2>&1; then
          ethtool "$default_iface" 2>&1
        elif [ -n "$default_iface" ] && [ -r "/sys/class/net/$default_iface/speed" ]; then
          printf 'interface %s speed ' "$default_iface"
          cat "/sys/class/net/$default_iface/speed"
          printf 'interface %s duplex ' "$default_iface"
          cat "/sys/class/net/$default_iface/duplex" 2>/dev/null || echo unavailable
        else
          echo "Link details unavailable with commands present on this system"
        fi
      fi
      ;;
  esac
fi

marker "public address"
public_ip=
if command -v curl >/dev/null 2>&1; then
  public_ip=$(curl -4 -sS --fail --max-time 15 \
    https://checkip.amazonaws.com | tr -d '[:space:]')
fi
if [ -n "$public_ip" ]; then
  echo "$public_ip"
else
  echo "public address unavailable"
fi

ripe_resources=()
if [ -n "$public_ip" ]; then
  ripe_resources+=("public|$public_ip")
fi

for entry in "${TARGETS[@]}"; do
  label=${entry%%|*}
  rest=${entry#*|}
  host=${rest%%|*}
  role=${rest#*|}
  case "$role" in
    handshake|handshake-download)
      marker "who owns $label"
      probe_output=$(./tlscheck -4 "$host" 2>&1)
      probe_status=$?
      printf '%s\n' "$probe_output"
      echo "tlscheck address probe exit status: $probe_status"
      ipaddr=$(printf '%s\n' "$probe_output" |
        sed -nE 's/.* -> ([0-9]+\.[0-9]+\.[0-9]+\.[0-9]+):[0-9]+ \(IPv4\).*/\1/p' |
        sed -n '1p')
      if [ -n "$ipaddr" ]; then
        echo "target IPv4: $ipaddr"
        ripe_resources+=("$label|$ipaddr")
      else
        echo "target IPv4 unavailable"
      fi
      ;;
  esac
done

returned_asns=" "
for resource_entry in "${ripe_resources[@]}"; do
  label=${resource_entry%%|*}
  resource=${resource_entry#*|}
  marker "who owns $label $resource"
  result=$(curl -4 -sS --fail --max-time 30 \
    "https://stat.ripe.net/data/network-info/data.json?resource=$resource" 2>&1)
  status=$?
  if [ "$status" -eq 0 ]; then
    echo "$result"
    asns=$(printf '%s\n' "$result" |
      grep -oE '"asns"[[:space:]]*:[[:space:]]*\[[^]]*\]' |
      grep -oE '[0-9]+')
    for asn in $asns; do
      if [[ "$returned_asns" != *" $asn "* ]]; then
        returned_asns+="$asn "
      fi
    done
  else
    echo "RIPEstat network-info failed with status $status: $result"
  fi
done

if [ "$returned_asns" != " " ]; then
  for asn in $returned_asns; do
    marker "who owns AS$asn"
    result=$(curl -4 -sS --fail --max-time 30 \
      "https://stat.ripe.net/data/as-overview/data.json?resource=AS$asn" 2>&1)
    status=$?
    if [ "$status" -eq 0 ]; then
      echo "$result"
    else
      echo "RIPEstat AS overview failed with status $status: $result"
    fi
  done
else
  echo "No AS numbers returned"
fi

failed_handshakes=0
for entry in "${TARGETS[@]}"; do
  label=${entry%%|*}
  rest=${entry#*|}
  host=${rest%%|*}
  role=${rest#*|}
  case "$role" in
    handshake|handshake-download)
      marker "handshake $label"
      ./tlscheck -4 -n 5 "$host"
      status=$?
      echo "exit status: $status"
      if [ "$status" -ne 0 ]; then
        failed_handshakes=$((failed_handshakes + 1))
      fi
      ;;
  esac
done

for entry in "${TARGETS[@]}"; do
  label=${entry%%|*}
  rest=${entry#*|}
  host=${rest%%|*}
  role=${rest#*|}
  if [ "$role" = badssl ]; then
    marker "bad certificate $label"
    ./tlscheck -4 "$host"
    status=$?
    echo "exit status: $status"
    if [ "$status" -eq 1 ]; then
      echo "retrying after exit status 1"
      ./tlscheck -4 "$host"
      retry_status=$?
      echo "retry exit status: $retry_status"
    fi
  fi
done

failed_download_targets=0
download_format='time_namelookup=%{time_namelookup}s time_connect=%{time_connect}s time_appconnect=%{time_appconnect}s time_starttransfer=%{time_starttransfer}s time_total=%{time_total}s remote=%{remote_ip}:%{remote_port} local=%{local_ip}:%{local_port} http_status=%{http_code} bytes=%{size_download} speed=%{speed_download}B/s'

for entry in "${TARGETS[@]}"; do
  label=${entry%%|*}
  rest=${entry#*|}
  host=${rest%%|*}
  role=${rest#*|}
  if [ "$role" = handshake-download ]; then
    marker "download $label"
    url="https://${host}/debian/dists/trixie/main/binary-amd64/Packages.gz"
    echo "$url"
    target_failed=0
    for trial in 1 2; do
      echo "trial $trial"
      curl -4 -sS --fail --connect-timeout 15 --max-time 300 \
        -o /dev/null -w "$download_format\n" "$url"
      status=$?
      echo "curl exit status: $status"
      if [ "$status" -ne 0 ]; then
        target_failed=1
      fi
    done
    if [ "$target_failed" -ne 0 ]; then
      failed_download_targets=$((failed_download_targets + 1))
    fi
  fi
done

for entry in "${TARGETS[@]}"; do
  label=${entry%%|*}
  rest=${entry#*|}
  host=${rest%%|*}
  role=${rest#*|}
  if [ "$role" = handshake-download ]; then
    marker "route $host"
    if command -v mtr >/dev/null 2>&1; then
      mtr -n -z -T -P 443 -r -c 3 "$host"
      status=$?
      if [ "$status" -ne 0 ]; then
        echo "mtr unavailable or permission issue (exit status $status)"
      fi
    else
      echo "mtr not available; graceful route measurement skip"
    fi
  fi
done

marker "neighbors again"
if command -v ip >/dev/null 2>&1; then
  ip neigh
elif command -v arp >/dev/null 2>&1; then
  arp -an
else
  echo "No neighbor table inspection command available"
fi

combined=$((failed_handshakes + failed_download_targets))
printf '=== done in %d s, %d handshake targets failed, %d download targets failed (%d total) ===\n' \
  "$SECONDS" "$failed_handshakes" "$failed_download_targets" "$combined"
exit 0
