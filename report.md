## Predictions:

1. For TLS 1.3, how many round trips the handshake takes, so how the handshake time should compare with the connect time to Japan.
- **My Answer:** One round trip. The TCP connect is also one round trip, so the TLS 1.3 handshake to Japan should take about as long as the connect, plus a few ms for cryptography. I measured a 199 ms minimum connect from Onyx earlier, so I expect a handshake of about 200-210 ms.
- **Copilot Comment:** Mostly correct. TLS 1.3 performs one handshake
  round trip after the TCP connection is established, for a 1-RTT
  handshake with no 0-RTT. Thus, to Japan the TLS timing should be on the
  order of the TCP connect time, but the actual relationship depends on
  RTT, packet loss, and certificate/key work. The 199 ms/200-210 ms
  estimate is reasonable as a prediction if 199 ms is representative.
2. How many different autonomous systems your packets cross from Onyx to Japan.
- **My Answer:** Five: Boise State, a regional research network, a national research network such as Internet2, a Japanese academic network such as SINET, and JAIST.
- **Copilot Comment:** This is a plausible route sketch, but the
  prediction is not fully justified because an AS count must come from
  traceroute/AS lookup at the destination and can change. It is better to
  report the measured hop-to-AS transitions than infer the count from the
  institution names.
3. Which of the five badssl.com hosts in Task 4 tlscheck will fail, and which of its four checks each one will fail.
- **My Answer:**  I expect these failures:
   - expired.badssl.com: fails only the date check.
   - wrong.host.badssl.com: fails only the hostname check. Its wildcard, *.badssl.com, covers one label, not two.
   - self-signed.badssl.com: fails only the trust check.
   - untrusted-root.badssl.com: fails only the trust check.
   - revoked.badssl.com: passes if tlscheck does no CRL or OCSP lookup, because revocation isn't visible in the certificate itself.
- **Copilot Comment:** Correct. `expired.badssl.com` fails **dates**,
  `wrong.host.badssl.com` fails **name**, `self-signed.badssl.com` fails
  **root**, and `untrusted-root.badssl.com` fails **root**.
  `revoked.badssl.com` passes all four custom checks. For a one-certificate
  self-signed chain, **links** should pass vacuously; revocation is not
  visible to these four checks.
4. Your laptop's link has a rate: the transmit rate on Wi-Fi, or the link speed on a cable. Whether the 13 MB download from Utah to your laptop will run faster or slower than that rate, and by roughly how much.
- **My Answer:** Slower, by roughly 5 times. The link rate covers only the hop to my router and includes Wi-Fi overhead. The download is also limited by my ISP plan and by TCP slow start: at a 36 ms RTT, 13 MB takes about 10 round trips to ramp up, or about 0.4 s. That caps the average near 300 Mbps even with no other limit.
- **Copilot Comment:** The conclusion is likely correct, but "roughly five
  times slower" and "about 10 round trips" are unsupported numerical
  guesses. The actual laptop link rate must be measured (Wi-Fi transmit
  rate or Ethernet link speed), then compared with measured download
  throughput. TCP slow start and the 36 ms RTT can limit a small transfer,
  but the Utah server, ISP, congestion, or packet loss can also limit it.
5. Whether www.boisestate.edu hands the same certificate chain to all three vantage points.
- **My Answer:** Yes, all three get the same chain. A certificate is tied to the hostname, not to the client's location, so even different servers would normally present the same one.
- **Copilot Comment:** Likely correct, but not guaranteed. The hostname
  identity does not ensure identical chain configuration across vantage
  points: edge/CDN deployments can have different intermediates or chain
  order. Confirm this by comparing the exact SHA-256 chain output from all
  three vantage points.

## Task 5: Analyze

### 1. Encapsulation

My laptop's link was **Wi-Fi**: 802.11ax to an iPhone hotspot, using WPA3 with CCMP. With an MSS of 1,460 and 12 bytes of TCP options, each segment carries **1,448 payload bytes**, and the IP packet is 20 + 32 + 1,448 = 1,500 bytes.

The innermost layer is the TLS record. Packages.gz travels as TLS 1.3 records of up to 16 KB. Each record adds a 5-byte header, a 1-byte inner content type and a 16-byte GCM tag, which is 22 bytes per 16,384 bytes. A record spans about 11 segments, so a typical segment is pure ciphertext and the TLS overhead averages about 2 bytes per segment. That leaves **about 1,446 file bytes per segment**. (The HTTP response headers appear only in the first segment.)

**802.11 frame (the link I used):**

```
| 802.11 QoS MAC hdr 26 | CCMP hdr 8 | LLC/SNAP 8 | IP 20 | TCP 20+12 | [TLS ciphertext 1,448 ≈ 1,446 file] | CCMP MIC 8 | FCS 4 |
```

- Total: 1,554 bytes.
- The file is **1,446 / 1,554 ≈ 93.1 %** of the frame.
- Using the textbook's 30-byte header with no security: 30 + 8 + 1,500 + 4 = 1,542 bytes, which gives 93.8 %.
- 802.11 also spends air time on the PHY preamble, the backoff and the ACK, which don't count as frame bytes.

**Ethernet frame (the other link):**

```
| preamble+SFD 8 | Eth hdr 14 | IP 20 | TCP 32 | [1,448 ≈ 1,446 file] | FCS 4 | inter-frame gap 12 |
```

- The frame is 1,518 bytes, and 1,538 counting the preamble and gap.
- The file is **1,446 / 1,538 ≈ 94.0 %** (95.3 % of the frame alone).

My WSL `eth0` actually has an MTU of 1,428, so the real MSS there would be 1,388. The question's assumption overrides that.

### 2. Counting round trips

From my laptop, using curl's running totals:

| Step | Utah T1 | Utah T2 | Japan T1 | Japan T2 |
|---|---|---|---|---|
| DNS | 34.0 ms | 37.7 ms | 23.9 ms | 61.8 ms |
| TCP handshake | 75.1 ms (1.7 RTT) | 56.3 ms (1.2) | 162.6 ms (1.0) | 190.9 ms (1.2) |
| TLS handshake | 73.7 ms (1.6) | 79.1 ms (1.7) | 360.3 ms (2.3) | 504.8 ms (3.2) |
| Handshake to first byte | 71.1 ms (1.6) | 63.2 ms (1.4) | 359.4 ms (2.3) | 179.2 ms (1.1) |
| RTT used (minimum connect) | 45.3 | 45.3 | 157.1 | 157.1 |

**DNS.** The lookup goes to the local resolver (the iPhone or Verizon), not to the mirror, so it isn't measured in mirror RTTs. It's about one RTT to a resolver that already has the answer cached.

**Why Utah shows 1.3 to 1.7 RTT per step.** The cellular RTT at that moment was above its minimum: the handshake run measured connects of 52 to 72 ms. Allowing for that jitter, the counts are:

- TCP: 1 RTT
- TLS: 1 RTT for Utah, 2 for Japan
- Request to first byte: 1 RTT

**Total versus plain HTTP.** Before the first byte arrives, the download takes **3 RTTs for Utah and 4 for Japan, plus DNS**. Plain non-persistent HTTP in section 2.2 takes **2 RTTs** plus transmission time. TLS adds one round trip, or two when the server sends a HelloRetryRequest.

**curl versus tlscheck to Japan.** They do *not* differ by a round trip, because both clients pay the extra round trip explained in question 11:

| Vantage point | curl TLS time | tlscheck median | RTT | Round trips |
|---|---|---|---|---|
| Laptop | 360 / 505 ms | 496 ms | 157 | about 2 (noisy) |
| Onyx | 290 ms | 274 ms | 132 | about 2 |
| Codespace | 246 ms | 242 ms | 117 | about 2 |

### 3. Who owns your addresses

| Vantage point | Interface address / prefix | Public address | AS | Announced prefix | Behind NAT? |
|---|---|---|---|---|---|
| Laptop | 172.31.129.113/20 (WSL2 virtual NIC, RFC 1918) | 174.230.196.5 | AS6167 CELLCO-PART (Verizon Business) | 174.230.192.0/18 | **Yes.** It's NATed several times: WSL to Windows, Windows to the iPhone hotspot, and probably Verizon's carrier-grade NAT. |
| Codespace | 10.0.4.104/16 (RFC 1918) | 20.171.127.71 | AS8075 Microsoft | 20.160.0.0/12 | **Yes**, through Azure's source NAT. |
| Onyx | 132.178.227.11/25 | 132.178.227.11 | AS46662 BSU-AS (Boise State University) | 132.178.0.0/16 | **No.** Its interface address is its public address. |

**Which routers know each prefix:**

- **Onyx's /25** is a subnet of the /16. Only routers inside Boise State know it, through BSU's intra-AS routing (an IGP such as OSPF, or static routes). The rest of the Internet sees only the aggregate **/16**, which AS46662 announces with **eBGP** and which spreads through other ASes with iBGP.
- **The /18 and the /12** are likewise announced by Verizon and Microsoft through BGP.
- **172.31.128.0/20 and 10.0.0.0/16** are private. Only the local host or virtual network knows them, through connected or DHCP routes. They're never announced in BGP, which is why NAT is needed.

### 4. The AS path

**From Onyx to Utah (198.60.22.13):**

| Hop | Address | AS |
|---|---|---|
| 1 | 132.178.227.1 | 46662 Boise State |
| 2 | ??? | (no reply) |
| 3 | 132.178.1.147 | 46662 |
| 4 | 132.178.1.98 | 46662 |
| 5 | 209.249.232.13 | **6461 Zayo** ← crosses 46662 → 6461 |
| 6–9 | ??? | (no reply; the 6461 → 3356 crossing happens in here) |
| 10 | 4.69.220.109 | **3356 Lumen (Level 3)** |
| 11 | 4.35.168.186 | 3356 |
| 12 | 166.70.1.2 | **6315 XMission** ← crosses 3356 → 6315 |
| 13 | 198.60.22.13 | 6315 |

The BGP AS path to 198.60.22.0/24, as Onyx's border router sees it, is **6461 3356 6315**. Including Boise State, that's **four ASes**.

**From Onyx to Japan (150.65.7.130):**

| Hop | Address | AS |
|---|---|---|
| 1 | 132.178.227.1 | 46662 |
| 2 | 10.1.2.53 | private address inside BSU |
| 3 | 132.178.1.147 | 46662 |
| 4 | 132.178.1.102 | 46662 |
| 5 | 74.118.19.33 | **46435 IRON (Idaho Regional Optical Network)** ← crossing |
| 6 | 74.118.19.130 | 46435 |
| 7 | 64.57.28.206 | **11537 Internet2** ← crossing |
| 8 | 163.253.1.157 | 11537 |
| 9 | 163.253.2.55 / .51 / .53 | 11537 (three addresses: equal-cost multipath) |
| 10 | 203.181.248.142 | **2907 SINET** ← crossing; the RTT jumps from 27 to 124 ms, the Pacific crossing |
| 11–14 | 203.178.136.x / 138.x | **2500 WIDE** ← crossing |
| 15 | 150.65.7.130 | **17932 JAIST** ← crossing |

The AS path is **46435 11537 2907 2500 17932**, or **six ASes** including BSU.

**Intra-AS hops.** Hops 1–4 inside BSU, hops 7–9 inside Internet2 and hops 11–14 inside WIDE were chosen by each AS's own IGP. Hops 10–11 inside Lumen on the Utah path were chosen the same way. The AS boundaries were chosen by BGP policy.

**My prediction:** I predicted **five** ASes for Japan: Boise State, a regional research network, a national research network such as Internet2, a Japanese academic network such as SINET, and JAIST. The structure was right, and I named most of them correctly. The one I missed was **WIDE (AS2500)**, which carries the traffic for four hops between SINET and JAIST, so the actual count was six.

### 5. Link state and distance vector by hand

**Link costs** (minimum connect time, rounded to the nearest millisecond):

| | U | G | J |
|---|---|---|---|
| L | 45 | 172 | 157 |
| O | 42 | 146 | 132 |
| C | 21 | 139 | 117 |

**Dijkstra from L.** Each cell is D(x), p(x).

| Step | N' | U | G | J | O | C |
|---|---|---|---|---|---|---|
| 0 | L | **45, L** | 172, L | 157, L | ∞ | ∞ |
| 1 | L U | | 172, L | 157, L | 87, U | **66, U** |
| 2 | L U C | | 172, L | 157, L | **87, U** | |
| 3 | L U C O | | 172, L | **157, L** | | |
| 4 | L U C O J | | **172, L** | | | |
| 5 | L U C O J G | | | | | |

At step 2, the paths through C were worse for both G (205 against 172) and J (183 against 157). At step 3, the paths through O were worse too (233 and 219).

The resulting paths from L are: U = 45; C = 66 via U; O = 87 via U; J = 157 direct; G = 172 direct.

**One round of distance vector at J.** J starts with its own links: D_J = {L 157, O 132, C 117}. Its neighbours send vectors holding only their own links:

- D_L = {U 45, G 172, J 157}
- D_O = {U 42, G 146, J 132}
- D_C = {U 21, G 139, J 117}

Applying the Bellman-Ford equation, D_J(y) = min over v of {c(J,v) + D_v(y)}:

| y | Through L | Through O | Through C | New D_J(y) |
|---|---|---|---|---|
| L | 157 | ∞ | ∞ | 157 |
| O | ∞ | 132 | ∞ | 132 |
| C | ∞ | ∞ | 117 | 117 |
| U | 202 | 174 | **138** | **138, via C** |
| G | 329 | 278 | **256** | **256, via C** |

**Why traffic from my laptop to Onyx doesn't go through Salt Lake City.** In this graph, the cheapest L→O path is L→U→O at 87. That isn't how real traffic flows, for three reasons:

- The "links" aren't links. Each one is a whole end-to-end path through many routers.
- U is a mirror, a host, and hosts don't forward other people's packets.
- Real forwarding is decided by **BGP between ASes** and each AS's **IGP inside it**. Verizon hands the traffic to whichever neighbour its routing policy prefers for 132.178.0.0/16, based on local preference, AS-path length and hot-potato routing, not on lowest latency.

### 6. Near is not fast

| Vantage point | CDN handshake | Utah handshake |
|---|---|---|
| Laptop | 77.5 ms (connect 49.7) | 68.6 ms (connect 45.3) |
| Onyx | 21.5 ms (connect 11.3) | 58.3 ms (connect 41.6) |
| Codespace | 14.4 ms (connect 8.6) | 25.6 ms (connect 20.5) |

**Where example.com resolved.** It didn't resolve to one address everywhere, but both addresses belong to Cloudflare:

- My laptop got 104.20.23.154 every time.
- Onyx got 172.66.147.243 in the address probe and 104.20.23.154 in the handshake run.
- Codespace got 172.66.147.243, and 104.20.23.154 once.

**Who announces it.** Both addresses are announced by **AS13335 Cloudflare**, in 104.20.16.0/20 and 172.66.144.0/20.

**How one address is close to everyone.** Section 5.4 describes this as **IP anycast**. Cloudflare announces the same prefix through BGP from many data centres. Each AS's routers pick the best BGP route to that prefix, which usually leads to the nearest one. So "the same address" is a different machine for each vantage point, and it's always close: 11 ms from Onyx and 9 ms from Codespace. Fastly does the same for www.boisestate.edu, which is 1.2 ms from Codespace.

On my laptop, the CDN and Utah look the same (about 45–50 ms) because the cellular access network adds about 40 ms before traffic even reaches the Internet. That first hop sets the floor for every target.

### 7. Which addresses change

**Default gateways:**

| Vantage point | Gateway IP | Gateway MAC | Vendor |
|---|---|---|---|
| Laptop (WSL) | 172.31.128.1 | 00:15:5d:15:17:45 | **Microsoft**: the Hyper-V virtual switch that gives WSL2 its network. (The real Wi-Fi next hop is the iPhone, BSSID 26:84:fe:a0:53:c4.) |
| Onyx | 132.178.227.1 | 0c:d0:f8:cf:ec:eb | **Cisco Systems** |
| Codespace | 10.0.0.1 | 12:34:56:78:9a:bc | **None** |

**Why Codespace's gateway has no vendor.** The first byte is 0x12 = 0001 0010.

- Bit 0, the I/G bit, is 0, so the address is unicast.
- Bit 1, the U/L bit, is **1**, so the address is **locally administered**. It isn't an IEEE-assigned vendor prefix at all.

Azure answers every VM's ARP request for its gateway with this placeholder MAC, because the "gateway" is a function of the virtual network, not a physical box. The iPhone's BSSID, 0x26 = 0010 0110, is locally administered for the same reason: iOS randomizes it.

**One outbound Japan segment from my laptop** (the ACK direction):

| | Source MAC | Destination MAC | Source IP:port | Destination IP:port |
|---|---|---|---|---|
| Leaving the laptop (WSL eth0) | WSL vNIC | 00:15:5d:15:17:45 | 172.31.129.113:34756 | 150.65.7.130:443 |
| Leaving the first router (Windows host, onto Wi-Fi) | 60:ff:9e:34:a9:d8 (Wi-Fi card) | 26:84:fe:a0:53:c4 (iPhone AP; address 1 of the 802.11 frame) | Windows' hotspot address (rewritten by NAT) | 150.65.7.130:443 |

**What changed.** The MAC addresses changed at every hop. The destination IP and port never changed. The source IP and port changed at each NAT: in Windows, at the iPhone, and at Verizon, ending as 174.230.196.5. On Onyx, which has no NAT, only the MACs would change between hops.

### 8. Who checked your bytes

| Check | What it covers | Where it's checked | Catches Trudy? |
|---|---|---|---|
| 802.11 FCS (CRC-32) | The whole Wi-Fi frame | Each wireless hop | No. It isn't keyed, so she recomputes it. |
| WPA3 CCMP MIC | The Wi-Fi frame body | Only the laptop ↔ iPhone hop | Only on that one hop |
| Cellular link CRCs and Ethernet FCS (CRC-32) | Each frame | Each link | No |
| IPv4 header checksum | The IP header only, not the data | Recomputed by every router (because TTL changes) | No |
| TCP checksum | Pseudo-header, header and payload (16-bit ones' complement) | The ends only, though NATs rewrite it | No |
| **TLS AEAD tag (AES-GCM, 16 bytes)** | Each record's ciphertext, with its header as associated data | **End to end** | **Yes** |
| (Bonus) gzip CRC-32 in Packages.gz | The decompressed file | The application | No |

**Only TLS catches a deliberate change.** Every CRC and checksum is a public function: anyone who changes a byte can recompute the check. The GCM tag is computed with a **secret session key** that only the two endpoints know, and the key comes from a handshake the server authenticated with its certificate. Trudy can't produce a valid tag without that key. WPA3's MIC is also keyed, but it ends at the iPhone, so tampering anywhere beyond the hotspot goes unnoticed.

### 9. Your laptop's link

| Property | Value |
|---|---|
| Link | Wi-Fi (MediaTek MT7925) to an iPhone hotspot |
| Standard | **802.11ax** (Wi-Fi 6), WPA3-SAE with CCMP |
| Band and channel | **5 GHz, channel 149** |
| Width | Not reported. The 1,201 Mbps rate matches HE with **80 MHz, 2 spatial streams, MCS 11**, so the width was almost certainly 80 MHz. |
| Signal | 90 %, RSSI **−38 dBm** |
| Noise | Not reported by netsh |

**SNR.** Assuming a typical noise floor of about −92 dBm for an 80 MHz channel, the **SNR is about −38 − (−92) ≈ 54 dB**. That's excellent, which is why the card chose MCS 11.

**Rate versus throughput.** The Utah download ran at about **10.05 MB/s ≈ 80 Mbps**, roughly **7 % of the 1,201 Mbps link rate**, or about 15 times slower.

**My prediction:** I predicted the download would run **slower, by roughly 5 times**. The direction was right, but it was about three times too optimistic. My slow-start reasoning was sound: with an initial window of 10 segments (about 14.5 KB) doubling every round trip, 13.3 MB needs about 2¹⁰ initial windows, so about 10 round trips. At 36 ms that's about 0.36 s, which caps the average near 300 Mbps.

Codespace confirms that model: with a 20.5 ms RTT to Utah, it transferred the file in about 0.22 s (about 11 round trips) and averaged 367 Mbps.

My laptop missed the prediction for two reasons:

- **It was on the iPhone hotspot**, not my home ISP, so its RTT was 45 ms rather than 36.
- **Verizon's cellular path capped it at about 80 Mbps.** Slow start alone would have allowed about 230 Mbps at a 45 ms RTT.

**Why Wi-Fi never delivers its transmit rate to TCP.** Section 7.3 lists what 802.11 spends air time on that full-duplex switched Ethernet doesn't:

- DIFS/AIFS waits and random backoff (CSMA/CA)
- A PHY preamble and header on every frame
- SIFS plus a link-layer ACK for every data frame, and optionally RTS/CTS
- Retransmissions after collisions or fading
- Beacons and management frames

The channel is also **half-duplex and shared**: TCP's ACKs, the AP's own traffic and neighbouring networks all contend for the same air. Switched Ethernet sends both directions at once with no contention and no per-frame ACKs.

### 10. Is your link the bottleneck?

| Download | Laptop | Onyx | Codespace |
|---|---|---|---|
| Utah | 80.3 / 80.5 Mbps | 114.7 / 127.8 Mbps | 367 / 351 Mbps |
| Japan | 3.2 / 4.2 Mbps | 8.0 / 3.5 Mbps | 25.2 / 21.9 Mbps |

**My laptop's Wi-Fi was not the bottleneck for either download.**

- **Utah** was limited by Verizon's cellular path, about 80 Mbps in both trials. As question 9 explains, that's also why my prediction of about 300 Mbps missed.
- **Japan** was limited by the **long RTT combined with packet loss**.

**What's limiting Japan.** Slow start doubles cwnd every RTT. To fill an 80 Mbps path at a 157 ms RTT, cwnd needs the bandwidth-delay product, about 1.6 MB or 1,100 segments, which takes about 7 RTTs ≈ 1.1 s. Without loss, the 13.3 MB file would have arrived in about 3 s. It took 25–34 s.

So the connection spent most of its time in congestion avoidance after losses. Each loss halves cwnd, and it then grows back by only one MSS per 157 ms RTT. Throughput scales roughly with 1/(RTT·√p). The other two vantage points show the same pattern: the trial-to-trial spread on Onyx (8.0 against 3.5 Mbps) and Codespace's much higher rate at a similar RTT both point to loss, not a fixed window.

**If the Wi-Fi rate dropped mid-download.** Rate adaptation would cut the link's capacity. Packets would queue at the iPhone, raising the RTT, and 802.11 retries would add jitter. TCP would see a larger, more variable RTT, which inflates its RTO, and possibly losses or duplicate ACKs, which halve cwnd. If enough retries failed outright, a timeout would drop it back into slow start. Because Japan's bottleneck was only about 4 Mbps, the drop would matter only if the new Wi-Fi rate fell to about that level.

### 11. The handshake

The ratio is the median handshake time divided by the minimum connect time.

| Target | Group | Laptop | Onyx | Codespace |
|---|---|---|---|---|
| boise-state | x25519 | 1.26 | 1.31 | 4.8\* |
| cdn | x25519 | 1.56 | 1.90 | 1.67 |
| Utah | x25519 | 1.51 | 1.40 | 1.25 |
| California | x25519 | 1.55 | 1.55 | 1.65 |
| New York | x25519 | 1.47 | 1.07 | 1.05 |
| Germany | x25519 | 1.57 | 1.07 | 1.04 |
| **Japan** | **secp256r1** | **3.16** | **2.07** | **2.08** |

\* At a 1.2 ms RTT, the server's signing and processing time of about 4 ms dominates. That's computation, not extra round trips. Ratios between 1.2 and 1.9 elsewhere are one round trip plus processing time or jitter.

**One round trip:** every target except Japan. **About two:** Japan, at every vantage point. (My laptop's 3.2 is cellular noise; its minimum handshake, 403 ms, gives 2.6.)

**My prediction:** I predicted the handshake to Japan would take **one round trip**, about as long as the connect plus a few milliseconds for cryptography, or about 200–210 ms from Onyx. The rule was right for every other target, but **wrong for Japan**: from Onyx the handshake took about 274 ms against a 132 ms connect, which is two round trips. My 199 ms connect time from earlier also wasn't representative of this run, which measured a 132 ms minimum.

**Why Japan takes two.** The cause is a HelloRetryRequest. To confirm it, run:

```
openssl s_client -connect ftp.jaist.ac.jp:443 -servername ftp.jaist.ac.jp -trace </dev/null 2>&1 | grep -E -i 'HelloRetryRequest|key_share|NamedGroup'
```

The trace should show:

1. The ClientHello offering a key share only for x25519 (and perhaps X25519MLKEM768), with secp256r1 listed in supported_groups but no key share for it.
2. The server answering with a **HelloRetryRequest that selects secp256r1**.
3. A second ClientHello carrying a P-256 key share.

That retry costs a full extra round trip. It's caused by the server's group configuration, not by the path, so it's **the same at every vantage point**, as the ratio of about 2.07 at both Onyx and Codespace shows.

### 12. The cipher suite

Take **TLS_AES_256_GCM_SHA384 with x25519**, which Utah and most targets used:

- **AES_256** in counter mode inside **GCM** provides **confidentiality**.
- **GCM's authentication tag** (GHASH) provides **integrity**. GCM is an AEAD mode, so one algorithm does both jobs.
- **SHA384** is the hash for the HKDF key schedule and the handshake transcript, including the Finished messages. It doesn't encrypt anything.
- **x25519** is ephemeral elliptic-curve Diffie–Hellman. It produces the shared secret and gives forward secrecy, but it proves nothing about who the other side is.
- **Authentication** isn't in the suite name at all. It comes from the server's **certificate chain**, validated up to a trusted root, and its **CertificateVerify** signature, where the server signs the handshake transcript with the certificate's private key using an algorithm negotiated separately (ECDSA or RSA-PSS). The Finished MACs then bind the whole handshake together.

None of my groups contain MLKEM. If one had (X25519MLKEM768), the ML-KEM half would be there to protect against "harvest now, decrypt later": someone recording traffic today and breaking ECDH later with a quantum computer running Shor's algorithm.

### 13. Who vouches for whom

**www.boisestate.edu.** The chain was **identical at all three vantage points**:

```
CN=boise-state.implem-fe4.ps-pantheon.com  (leaf, 89 days)
   ← CN=YR1, Let's Encrypt
      ← CN=Root YR, ISRG        (sent by the server, cross-signed by …)
         ← ISRG Root X1         (not sent; in the local trust store)
```

**Where the chain ends.** It ends at ISRG Root X1, which came from each machine's trust store, not from the server:

- Codespace and WSL (Ubuntu): the `ca-certificates` bundle in /etc/ssl/certs, which is Mozilla's list.
- Onyx (RHEL 9): /etc/pki/ca-trust, built by update-ca-trust from the same Mozilla list.

The server sends "Root YR" as a cross-signed intermediate because the new root isn't yet in most trust stores.

**My prediction:** I predicted all three vantage points would get the same chain, because a certificate is tied to the hostname, not to the client's location. **That was right**, and the data supports it well. The three vantage points reached *different* Fastly servers, at 1.2 ms from Codespace, 17 ms from Onyx and 41 ms from my laptop, yet each received the same chain. (It isn't guaranteed in general: a site can serve RSA and ECDSA certificates side by side, or different ones during a rotation.)

**A mirror: mirrors.xmission.com**

```
*.xmission.com (leaf, 198 days) ← DigiCert Global G2 TLS RSA SHA256 2020 CA1 ← DigiCert Global Root G2 (from the trust store)
```

There's one difference here. On Onyx, tlscheck reported "chain 0 is signed by DigiCert … CA1". That means Onyx's trust store holds the **intermediate** itself, so its chain ends one certificate earlier than on my laptop and Codespace. The server sent the same chain everywhere, but each client built a different path to a certificate it trusted.

**Total leaf validity:**

- 89–90 days: boise-state, cdn, California, Japan (Let's Encrypt and Cloudflare)
- 198 days: Utah, New York, Germany

**Why CAs issue short certificates on purpose.** The CA/Browser Forum's maximum is now 200 days, and it keeps shrinking. Revocation doesn't work reliably (see revoked.badssl.com in question 14), so a short lifetime caps how long a stolen key or mis-issued certificate stays useful. It also forces fresh validation of domain control and pushes everyone onto automated renewal (ACME).

### 14. Five ways to fail

| Host | Exit | Check that failed | Property it protects (§8.1) | OpenSSL agreed? |
|---|---|---|---|---|
| expired | 2 | dates (expired 4,267 days ago) | End-point authentication: the binding of key to name is no longer vouched for | Yes ("certificate has expired") |
| wrong.host | 2 | name | End-point authentication: you're talking to the host you asked for | Yes ("hostname mismatch") |
| self-signed | 2 | root | End-point authentication | Yes |
| untrusted-root | 2 | root | End-point authentication | Yes |
| **revoked** | **0** | **none** | (should have been end-point authentication) | Yes; OpenSSL also passed it |

Every failed check protects authentication. Confidentiality and integrity depend on it too: without authentication, I'd be encrypting securely to Trudy.

**My prediction:** I predicted expired would fail only the date check, wrong.host only the name check (because the wildcard \*.badssl.com covers one label, not two), self-signed and untrusted-root only the trust check, and revoked would pass, because revocation isn't visible in the certificate itself. **All five matched exactly.**

The links check on self-signed.badssl.com didn't pass "vacuously", as one might assume. tlscheck reported "1 certificates, every signature checks", which means it verified the certificate's signature on itself. A self-signed certificate is internally consistent; it just has no trusted issuer.

**The one that passed every check: revoked.badssl.com.** To catch it, tlscheck would need to check revocation. It could fetch the CRL named in the leaf's CRL Distribution Points extension and look for the certificate's serial number, or request a stapled OCSP response. Let's Encrypt has dropped OCSP, so here that means the CRL.

**Another check a browser makes.** A browser checks that every certificate that signed another has **basicConstraints CA:TRUE**. If nobody checked, anyone holding an ordinary leaf certificate, for example for trudy.com, could use its key to sign a certificate for bank.com, and the chain would verify. (Browsers also check key usage and EKU = serverAuth, and require Certificate Transparency SCTs.)

**Why untrusted-root's perfect chain is still worthless.** Valid signatures only prove the chain is internally consistent. Anyone can generate a root key, call it "Bank Root CA", and sign anything with it, and every link will check out. Trust has to start from something Trudy can't create: a root that was already in my trust store before the connection began. The root check is what ties the chain to that pre-installed root.

### 15. What the network still sees

I picked **my laptop**, which sits behind Windows' NAT, the iPhone hotspot and Verizon. (Codespace is NATed too.) Whoever runs the hotspot, or Verizon, could still learn the following about the Japan download:

- **Addresses and ports:** my address, 150.65.7.130:443, and client ports 34756 and 52240, though NAT rewrote those. From the IP, they can tell it's JAIST in Japan (AS17932).
- **The site name**, twice:
  - In the **DNS query** for ftp.jaist.ac.jp, which went out in plain text and took 24–62 ms.
  - In the **SNI** field of the ClientHello.
- **When:** starting 23:56:52 UTC, two transfers lasting **33.6 s and 25.3 s**.
- **How much:** about **13.3 MB each** (13,335,627 bytes plus overhead), at 3.2–4.2 Mbps. That exact size matches Debian trixie's amd64 Packages.gz, so the specific file can be inferred from the size alone, even though the URL path was encrypted.
- **More from the handshake:**
  - The cipher suite and the secp256r1 HelloRetryRequest, both visible in the clear ServerHello.
  - The ALPN value.
  - The ClientHello fingerprint, which distinguishes curl from tlscheck.
  - An RTT of about 157 ms, worked out from TCP timing.
  - Record and packet sizes.
- **The whole measurement session:** five handshake-only connections to each of seven hosts, the badssl.com tests and the RIPEstat lookups, all within about two minutes.

**What TLS 1.3 encrypts and what it leaves in the clear.** TLS 1.3 encrypts everything after the ServerHello: EncryptedExtensions, **the server's certificate** (sent in the clear in TLS 1.2), CertificateVerify, Finished, the HTTP request with its path and headers, and the file. It can't hide four things:

- **IP and TCP headers.** TLS runs on top of TCP, and routers and NATs need those headers to forward and translate packets.
- **SNI.** The server needs the name *before* any keys exist, so it can pick the right certificate. Encrypted Client Hello (ECH) is the fix.
- **DNS.** It's a separate protocol, unless I use DNS over HTTPS.
- **Sizes and timing.** Encryption hides the content but not the shape of the traffic.

## Task 6 - Catch the agent

With the agent, I never really noticed anything that was incorrect. Checking it multuiple times and reading what it was doing all made sense to me and got the entire thing working. One thing it did claim that I saw might have been wrong is when it was talking about the amount of bytes of file data per TCP segment. It got the number 1,438 by subtracting the TLS record overhead as if one TLS record fit neatly inside each 1460-bute TCP payload. Since TCP segments and TLS records dont have to align, a segment might contain part of a larger TLS record, so it's file-data portion might be different.