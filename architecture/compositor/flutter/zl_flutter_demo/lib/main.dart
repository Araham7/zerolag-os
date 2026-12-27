// zl_flutter_demo: Flutter ki Settings screen, ZeroLag ke zl-flutter embedder se seedha zl-display pe.
// zl-ui-demo, zl-lvgl aur zl-qt-demo jaisi screen, taaki wahi nakli-ungli test chale.
import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';

void main() {
  runApp(const ZlApp());
  SchedulerBinding.instance.addTimingsCallback((ts) {
    for (final t in ts) {
      debugPrint('zl-flutter-timing vsync ${t.vsyncOverhead.inMilliseconds} build ${t.buildDuration.inMilliseconds} '
          'raster ${t.rasterDuration.inMilliseconds} total ${t.totalSpan.inMilliseconds} ms');
    }
  });
}

class ZlApp extends StatelessWidget {
  const ZlApp({super.key});
  @override
  Widget build(BuildContext context) => MaterialApp(
        debugShowCheckedModeBanner: false,
        theme: ThemeData(colorSchemeSeed: const Color(0xFF00B8C8), useMaterial3: true, fontFamily: 'DejaVuSans'),
        home: const Settings(),
      );
}

class Settings extends StatefulWidget {
  const Settings({super.key});
  @override
  State<Settings> createState() => _SettingsState();
}

class _SettingsState extends State<Settings> {
  double brightness = 0.5;
  bool wifi = false;
  int taps = 0;
  final sliderKey = GlobalKey(), switchKey = GlobalKey(), buttonKey = GlobalKey();

  // Widgets ki jagah (window ke andar) log mein; embedder screen ki jagah jod ke
  // "zl-ui: widget ..." line banata hai (send-input.py ui isi ko padhta hai).
  // inset: Material 3 Slider ka track widget se 24 px andar shuru hota hai; test ka script track
  // ko rect ke 14 px andar maanta hai, isliye slider ka rect 10 px andar chhapte hain.
  void report(GlobalKey k, String kind, String name, {double inset = 0}) {
    final box = k.currentContext!.findRenderObject() as RenderBox;
    final p = box.localToGlobal(Offset.zero);
    debugPrint('zl-flutter-widget $kind "$name" ${(p.dx + inset).round()} ${p.dy.round()} '
        '${(box.size.width - 2 * inset).round()} ${box.size.height.round()}');
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) {
      report(sliderKey, 'slider', 'Brightness', inset: 10);
      report(switchKey, 'toggle', 'Wi-Fi');
      report(buttonKey, 'button', 'Tap me');
      debugPrint('zl-flutter: widgets taiyaar');
    });
  }

  @override
  Widget build(BuildContext context) => Scaffold(
        body: Padding(
          padding: const EdgeInsets.all(24),
          child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
            const Text('ZeroLag OS  (Flutter)', style: TextStyle(fontSize: 28, fontWeight: FontWeight.bold)),
            const SizedBox(height: 18),
            Text('Brightness  ${(brightness * 100).round()}%', style: const TextStyle(fontSize: 18)),
            Slider(key: sliderKey, value: brightness, onChanged: (v) => setState(() => brightness = v)),
            Row(children: [
              const Text('Wi-Fi', style: TextStyle(fontSize: 18)),
              const Spacer(),
              Switch(key: switchKey, value: wifi, onChanged: (v) {
                setState(() => wifi = v);
                debugPrint('zl-flutter: wifi ${v ? "on" : "off"}');
              }),
            ]),
            const SizedBox(height: 18),
            SizedBox(
              width: double.infinity, height: 56,
              child: FilledButton(key: buttonKey, onPressed: () {
                setState(() => taps++);
                debugPrint('zl-flutter: taps $taps, brightness ${(brightness * 100).round()}%');
              }, child: const Text('Tap me', style: TextStyle(fontSize: 18))),
            ),
            const SizedBox(height: 18),
            Text('Taps: $taps', style: const TextStyle(fontSize: 18)),
          ]),
        ),
      );
}
