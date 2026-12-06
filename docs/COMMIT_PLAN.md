# Commit plan: each member commits their own layer

Grades can be scaled by Git history, so each member commits the part they will defend in the viva.
Commit in this order (each step leaves the repo consistent). Everyone first reads their
`docs/viva/M*.md` note.

**Setup for everyone:** clone the repo, then unzip `sp01-cold-chain.zip` *next to* it (so you have
`iot-project-cold-chain/` and `sp01/` side by side). Configure your own identity once:
```bash
git config user.name  "Your Name"
git config user.email "your-github-email@example.com"
```

## 1 · Menahil (M4): security, DevOps, QA
```bash
cd iot-project-cold-chain && git pull
cp -r ../sp01/.gitignore ../sp01/.gitattributes ../sp01/pki ../sp01/broker ../sp01/ota ../sp01/secrets ../sp01/.github .
mkdir -p tools docs/viva && cp -r ../sp01/tools/* tools/
cp ../sp01/docs/threat-model.md ../sp01/docs/gdpr.md docs/ && cp ../sp01/docs/viva/M4-security-devops.md docs/viva/
git add -A && git commit -m "Security & DevOps: PKI (ECDSA P-256), mTLS broker + ACL, OTA server, CI/CD, smoke tests, threat model, GDPR" && git push
```

## 2 · Abdullah (M3): backend stack
```bash
cd iot-project-cold-chain && git pull
cp -r ../sp01/docker-compose.yml ../sp01/nodered ../sp01/grafana ../sp01/dashboard ../sp01/README.md .
cp ../sp01/docs/requirements.md ../sp01/docs/demo-script.md ../sp01/docs/COMMIT_PLAN.md docs/ && cp ../sp01/docs/viva/M3-backend.md docs/viva/
git add -A && git commit -m "Backend: one-command Docker stack, Node-RED pipeline (GDPR, escalation, API), InfluxDB 3, Grafana, live WebSocket UI" && git push
```

## 3 · Tehreem (M2): networking
```bash
cd iot-project-cold-chain && git pull
cp -r ../sp01/fleet ../sp01/bench . && cp ../sp01/docs/viva/M2-networking.md docs/viva/
git add -A && git commit -m "Networking: MQTT v5 fleet simulator (LWT, store-and-forward), QoS/link-interruption benchmarks" && git push
```

## 4 · Noor (M1): firmware and TinyML
```bash
cd iot-project-cold-chain && git pull
cp -r ../sp01/firmware ../sp01/ml . && cp ../sp01/docs/viva/M1-firmware-tinyml.md docs/viva/
git add -A && git commit -m "Firmware: ESP32 FreeRTOS HAL, safety FSM, esp-mqtt mTLS, signed A/B OTA, TFLite Micro int8 model, Wokwi circuits, native tests" && git push
```

## 5 · Report (whoever edits it in Overleaf)
```bash
cp -r ../sp01/report . && git add -A && git commit -m "IEEE report" && git push
```
Upload the `report/` folder to Overleaf (New Project → Upload Project → zip of `report/`), compiler pdfLaTeX.

CI runs on every push, so steps 1–3 will show red runs (the other layers are not there yet). After step 4 the run on the Actions tab should be fully green.

On Windows without Git Bash, use PowerShell (`Copy-Item -Recurse ..\sp01\pki .`) or copy the folders in
File Explorer, then run the same `git add / commit / push` lines.
