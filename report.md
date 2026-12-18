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