import Quickshell
import Quickshell.Wayland
import Quickshell.Io
import QtQuick

Scope {
    id: root

    // ─── config.json ─────────────────────────────────────────────────────────
    readonly property string shellDirPath: Quickshell.shellDir.toString().replace(/^file:\/\//, "")
    property string position: "bottom"   // "top" | "bottom"
    property int fps: 50
    readonly property bool wavesPinnedBottom: position === "bottom"

    function appliquerConfig(raw) {
        let cfg;
        try { cfg = JSON.parse(raw); } catch (e) { return; }
        if (cfg.position === "top" || cfg.position === "bottom")
            root.position = cfg.position;
        const f = Number(cfg.fps);
        if (isFinite(f) && f > 0)
            root.fps = Math.max(1, Math.min(240, Math.round(f)));
    }

    FileView {
        id: configFile
        path: root.shellDirPath + "/config.json"
        printErrors: false
        watchChanges: true
        onFileChanged: reload()
        onTextChanged: {
            const raw = (typeof text === "function") ? text() : text;
            root.appliquerConfig(raw);
        }
    }

    onFpsChanged: {
        if (typeof cavaProc !== "undefined" && cavaProc.running) {
            cavaProc.running = false;
            cavaRestart.restart();
        }
    }
    Timer {
        id: cavaRestart
        interval: 50
        onTriggered: cavaProc.running = true
    }

    property var cavaData: []
    property string colorPrimary:    "#758dd7"
    property string colorSecondary:  "#836bc7"
    property string colorTertiary:   "#ae70c2"
    property string colorSurface:    "#1a1c23"
    property string colorSurfaceDim: "#121317"

    signal paintRequested()

    // ─── Lecture des couleurs Noctalia (synchro live) ─────────────────────────
    // Le fichier est régénéré par le template Noctalia à chaque changement de
    // palette ; FileView le surveille et relance la lecture → couleurs toujours
    // fraîches, sans redémarrer le spectrum.
    FileView {
        id: couleurs
        path: Quickshell.env("HOME") + "/.cache/noctalia/quickSoundWave-colors.js"
        watchChanges: true
        onFileChanged: reload()
        onTextChanged: { colorReader.running = false; colorReader.running = true; }
    }

    Process {
        id: colorReader
        running: true
        command: ["bash", "-c",
            "awk -F'\"' '/primary:/{p=$2} /secondary:/{s=$2} /tertiary:/{t=$2} " +
            "/surfaceDim:/{sd=$2} /surface:/ && !/Dim|Bright|Container/{sur=$2} " +
            "END{print p\"|\"s\"|\"t\"|\"sd\"|\"sur}' " +
            "$HOME/.cache/noctalia/quickSoundWave-colors.js"
        ]
        stdout: SplitParser {
            onRead: data => {
                var parts = data.split("|");
                if (parts.length >= 5) {
                    root.colorPrimary   = parts[0] || "#758dd7";
                    root.colorSecondary = parts[1] || "#836bc7";
                    root.colorTertiary  = parts[2] || "#ae70c2";
                    root.colorSurfaceDim = parts[3] || "#121317";
                    root.colorSurface   = parts[4] || "#1a1c23";
                    root.paintRequested();
                }
            }
        }
    }

    // ─── Source audio (cava) ──────────────────────────────────────────────────
    Process {
        id: cavaProc
        running: true

        command: ["sh", "-c", `
            cava -p /dev/stdin <<EOF
[general]
bars = 20
framerate = ${root.fps}
autosens = 1

[input]
method = pulse

[output]
method = raw
raw_target = /dev/stdout
data_format = ascii
ascii_max_range = 1000
bar_delimiter = 59

[smoothing]
monstercat = 1.5
waves = 0
gravity = 100
noise_reduction = 0.20

[eq]
1 = 1
2 = 1
3 = 1
4 = 1
5 = 1
EOF
        `]

        stdout: SplitParser {
            onRead: data => {
                let newPoints = data.split(";")
                    .map(p => parseFloat(p.trim()) / 1000)
                    .filter(p => !isNaN(p));

                if (newPoints.length === 0) return;

                let old = root.cavaData;
                if (old.length !== newPoints.length) {
                    root.cavaData = newPoints;
                } else {
                    let smoothed = [];
                    let factor = 0.3;
                    for (let i = 0; i < newPoints.length; i++) {
                        smoothed.push(old[i] + (newPoints[i] - old[i]) * factor);
                    }
                    root.cavaData = smoothed;
                }

                root.paintRequested();
            }
        }
    }

    Timer {
        interval: 3000
        repeat: true
        running: true
        onTriggered: {
            if (!cavaProc.running)
                cavaProc.running = true;
        }
    }

    Variants {
        model: Quickshell.screens

        PanelWindow {
            id: panelWindow
            required property var modelData
            screen: modelData

            implicitHeight: 200
            visible: true
            color: "transparent"
            WlrLayershell.layer: WlrLayer.Bottom
            exclusionMode: ExclusionMode.Ignore
            WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

            // Transparent aux clics : un Region vide => WindowTransparentForInput.
            // Sans ça, la bande de 200 px en bas bloque les tray-icons de la waybar.
            mask: Region {}

            // Toujours collé à gauche et à droite, en haut ou en bas selon
            // config.json (position: "top" | "bottom").
            anchors.left: true
            anchors.right: true
            anchors.top: !root.wavesPinnedBottom
            anchors.bottom: root.wavesPinnedBottom

            // ─── Canvas du visualiseur ────────────────────────────────────────────────
            Canvas {
                id: canvas
                anchors.fill: parent

                Connections {
                    target: root
                    function onPaintRequested() {
                        canvas.requestPaint();
                    }
                }

                onPaint: {
                    var ctx = getContext('2d');
                    ctx.clearRect(0, 0, width, height);

                    drawMountainWave(ctx, root.cavaData, false);
                }

                function drawMountainWave(ctx, data, isShadow) {
                    if (!data || data.length < 2) return;

                    // Orientation lue dans config.json (position)
                    var pinnedBottom = root.wavesPinnedBottom;
                    var edgeY = pinnedBottom ? height : 0;

                    // Dégradé construit à partir des couleurs Noctalia courantes
                    var gradient = ctx.createLinearGradient(0, 0, width, 0);
                    gradient.addColorStop(0.0, root.colorSurfaceDim);
                    gradient.addColorStop(0.3, root.colorPrimary);
                    gradient.addColorStop(0.6, root.colorSecondary);
                    gradient.addColorStop(1.0, root.colorPrimary);

                    ctx.beginPath();

                    if (isShadow) {
                        ctx.globalAlpha = 0.2;
                        ctx.save();
                        ctx.translate(0, pinnedBottom ? -10 : 10);
                        ctx.scale(1.02, 1.05);
                    } else {
                        ctx.globalAlpha = 0.80;
                    }

                    ctx.fillStyle = gradient;

                    // Vague : pend du bord haut, ou monte depuis le bord bas
                    ctx.moveTo(0, edgeY);
                    var startY = pinnedBottom ? height - data[0] * height : data[0] * height;
                    ctx.lineTo(0, startY);

                    var barWidth = width / (data.length - 1);

                    for (var i = 0; i < data.length - 1; i++) {
                        var xCurr = i * barWidth;
                        var yCurr = pinnedBottom ? height - data[i] * height : data[i] * height;

                        var xNext = (i + 1) * barWidth;
                        var yNext = pinnedBottom ? height - data[i + 1] * height : data[i + 1] * height;

                        var xMid = (xCurr + xNext) / 2;
                        var yMid = (yCurr + yNext) / 2;

                        ctx.quadraticCurveTo(xCurr, yCurr, xMid, yMid);
                    }

                    var lastX = (data.length - 1) * barWidth;
                    var lastY = pinnedBottom ? height - data[data.length - 1] * height : data[data.length - 1] * height;

                    ctx.lineTo(lastX, lastY);
                    ctx.lineTo(width, edgeY);
                    ctx.closePath();
                    ctx.fill();

                    if (isShadow) {
                        ctx.restore();
                    }
                }
            }
        }
    }
}
