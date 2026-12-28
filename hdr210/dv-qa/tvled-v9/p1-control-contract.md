# V9 P1 �������ſ���Э�� v1��������

��ģ�鲻�滻����֤��ԭͼ�� 15 ��ʵ�����ߡ�Ŀǰ�ǹ���Ƭ����������Ŀ��Ʋ㣬�����ѷ��е� HDMI �汾��û�� HDMI/DRS/HDR/��Ƶ�豸 API�����������ڣ�����Ⱦ�˵���OSD �����ָ�롣

## ���÷��߽�

- **���� guard** ������ռ׼�롢��ʱ�޵�������ɼ��ָ��������ӳ��̲�������αװ��Ƭ���š�
- �� P1 owner ��ʵ�����׼�롢����ȫ���ͽ��������� `Session::attach`��app �Ȳ� binary / manifest���ٽӹ���� P1 �ӽ��̵�ר�� stdin/stdout �� exitCode��stderr �����ſա�ԭ V9 stdin ֻ�� STOP����ֹ��������Э�顣���ֲ��ܴ����ļ�У�����Ȩ��
- P1 �ͻ��˽���ȷ�Ϻ󣬲Ž�����ͣ/�ָ�/������ת���������� UI �Ĳ�����ͼ������ Flutter �ؼ����ӵ�ԭʼ�ز���Flutter �ĸ�����������Լ���ȫ�� renderer ��ʧ���������� renderer ʧ���������� carrier ʧ�����˳�ȫ��������Ӧ�� owner ֪ͨ `end()`��
- ��һ owner �߳�/�¼�ѭ�����д������е��ã�Windows ���� `poll_pipe` ÿ�μ��ר�õĹܵ������� 512 �ֽڣ�����������ͣ��seek �͵ȴ� decoder �ڼ䱣����ѯ�� guard watchdog��Effects ������ص��������������룻����ص��ڼ䲻�ܽ��� stop����̨������ɺ��Ͷ�� owner �̡߳�
- ��ͣȷ�ϱ���ͬʱ������Ƶ����Ƶʱ�ӣ��ָ�ȷ�ϱ������߾�������`may_present(epoch)` ֻ�� active/playing ������һ��ʱΪ�档seek �� target �Ǵ�**ý�����**�Ƶ�΢�룻ԭ�� PTS �������㣬����������ͬһʱ����Ƚϡ��� seek ��ʼͣ�þ����������� `p1_video_run` �� poll ���� seek �����������¿���/����У��ɶ� BL/EL+RPU ����Ƶ���������������ܵ��� `seek_ready`����Ҫ�õ��������ɻ��ʱ��Ƶ���� ACK��
- ��Ӱ EOF Ӧ�ڸ�����������Ƶ�� drain �󽻸� `end(eof)`��������ĳ�������һ�ο��� EOF���Ϲܡ���ȡ�쳣����ʱ��ʧ�����û�ֹͣͨ��ͬһ���ݵȳ���֪ͨ guard������ɱ���ָ� owner���ⲿ����������ȷ���ܵ��Ͽ�/����������ֹʱ�ػ�������β�������˳���������ʾ����ָ���

## ����Э�飨����˽�йܵ��������������

�� ASCII��LF��ÿ�в����� 96 �ֽڣ�Windows ��Ҫ���ı�����ת����ͬһ�Ựֻ��һ���ͻ��ˡ�һ�� owner��`seq` �� 1 �ϸ������`generation` �� 1 ��ʼ�����ն˶Դ��󡢳�ʱ��δȷ�ϵĻָ�һ�ɱ��ش��������ط�������Զ����롣

| ���� | ��Ϣ |
|---|---|
| owner �� app | `P1 READY 1` |
| app �� owner | `C <seq> <generation> PAUSE 0` / `RESUME 0` / `SEEK <media_us>` / `STOP 0` |
| owner �� app | `A <seq> <result_generation> PAUSED` / `PLAYING`��ʵ�ʺ����ɺ� |
| owner �� app | `P1 STOPPING`���ػ��ظ�֮�� `P1 END EXACT` �� `P1 END UNKNOWN` |

��ͨ����ֻ����һ����;��STOP ��Խ����; SEEK����������ǰ��������ֻ����һ�λָ���Flutter �� EXACT ��ִ��stdout ���������ҽ��������˳���������ͬʱ����ǰ��������ͨ���档EXACT ���������ض����������ʵ�����ȷ�ϡ�

## �������

1. ʹ�� Windows ���� MinGW��`g++ -std=c++20 -Wall -Wextra -Werror -static -O2 p1-control-test.cpp -o <����QAĿ¼>/p1-control-mock.exe`���޲������и��ļ���״̬���� Win32 �ܵ����ԡ��� `--p1-mock-stdio` ����ģ�� stdin/stdout �Զˡ����õ������� owner�������滻���ļ���
2. �� FlyNarwhal ���� checkout�����ò��Խ��̻������� `YU_P1_CONTROL_MOCK` Ϊ�ձ����ģ������ƣ����� `flutter test --no-pub test/services/player/windows_tvled_p1_control_test.dart`������ Dart ����ʵ Windows �ӽ��̵�������ACK ���˳���
3. �д����ܱ�������Ƭ host �Խ���ʵ BL/EL����Ƶ��UI ��ݼ���ȫ�������¼����ò�Ʒ������·�������ɣ��ٰ��û�������֤��������ͷ������档����������ܾ��Է��г�ʱ�� HDMI ���š�

暂停态 seek：owner 接受后发 `P1 SEEK_PENDING <seek_seq> <new_epoch>`，不表示 seek 完成。没有实际音频回执时，用户可以点恢复，不必等待 seek future；app 发送新世代 RESUME，owner 通过 `prime_seek_resume` 预热新代音频，暂不放行载波和普通 UI。新世代 AV 已对齐时先回 SEEK 的 PAUSED ACK，再实际启用播放并回 RESUME 的 PLAYING ACK。待用户恢复期间原独立 guard 的许可与停止条件保持不变；STOP 可以随时打断二者。

实测：Windows 原生模拟 65 项断言，Flutter 14 项（含 Dart 与独立原生子进程命令/回执），静态分析通过。曾实测复现 Windows IOSink 在连续 SEEK/RESUME 时原写入尚未 flush 的失败，已将控制管道写入串行。暂停 seek 的预热同时要求用户明确恢复、目标世代视频已解出及 PTS 已到目标；未请求恢复时不触碰音频输出。离屏仅证实协议，不证实生产整片和电视。

## 原生全屏快捷键与紧急 STOP
Flutter 调用 p1ShortcutArgument(shortcutStore.getBinding)，将当前用户真实的播放/暂停、±10 秒、切全屏/退出键位编码为单个独立参数；native 用 KeyBindings::parse 严格验证。仅从已获焦点的本进程载波 HWND 的 WndProc 调用 handle_carrier_key；不读取别的窗口的输入，不用全局 hook，不发送模拟键，不叠加 OSD。按键重复和系统保留组合（Alt+F4、Win、Ctrl+Esc 等）正常交还系统。原生只发匹配后的 P1 KEY PAUSE|RESUME|SEEK <epoch> <arg>，不传原始键盘文本；全屏退出直接锁止呈现并请求恢复，不依赖 Dart 收到动作。实时 PTS 用媒体相对微秒，未知位置不可 seek。
正式连接 forAdmittedProcess 必须提供由 supervisor 建立的 session 私有 signalUrgentStop callback，直接置位独立内核停止事件。用户 STOP/协议错误/超时先置位，不等普通 stdin 写完，不杀恢复 owner；走文本 STOP 只是辅助手段，正式 owner 在暂停、阻塞或解码期间仍须独立观察此停止事件。退出后回到普通 UI 只在完整恢复回执之后；未证实恢复时继续阻挡自动播放。当前没有替换冻结的 V9 短测 host。
加入快捷键桥后：Windows 原生 87 项断言和 Flutter 17 项用例通过，Dart 静态分析无问题；本轮物理输出和焦点热键的真人操作未测。
