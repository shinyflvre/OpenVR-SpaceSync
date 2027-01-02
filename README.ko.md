<img width="1454" height="849" alt="Screenshot 2026-08-27 092708" src="https://github.com/user-attachments/assets/b02dc130-7f84-4ab7-bef0-c6c14b4dece0" />


# SpaceSync

> **안내:** OpenVR-SpaceSync는 Nyabsi의
> [OpenVR-SpaceOverride](https://github.com/Nyabsi/OpenVR-SpaceOverride)를 수정한 버전입니다 (Copyright (C) 2026 Nyabsi,
> AGPL-3.0). 원본에 대한 수정은 2026-08-23부터 Shinyflvres가 진행했습니다.
> 변경 내용은 [NOTICE.md](NOTICE.md)에 있습니다. 라이선스는 그대로 AGPL-3.0입니다. [LICENSE](LICENSE)를 참고하세요.

SpaceSync는 Lighthouse 장비(Vive/Tundra 트래커, Index 컨트롤러, 베이스스테이션)를 SLAM 헤드셋(Galaxy XR, Quest, Pico, Pimax, 그리고 Virtual Desktop, Steam Link, ALVR 등으로 스트리밍하는 모든 헤드셋)에 맞춰 줍니다. 헤드셋에 단 트래커나 헤드셋 자체 카메라가 두 트래킹 시스템의 관계를 드라이버에 알려 주기 때문에, 시간이 지나도 서로 어긋나지 않습니다.

Nyabsi의 [OpenVR SpaceOverride](https://github.com/Nyabsi/OpenVR-SpaceOverride)를 포크한 프로젝트이고, SpaceOverride는 pushrax의 [OpenVR SpaceCalibrator](https://github.com/pushrax/OpenVR-SpaceCalibrator)에서 출발했습니다. 두 분께 정말 감사드립니다.

> 베타 버전입니다. 제 환경은 Galaxy XR + Virtual Desktop, 머리에 Vive Tracker 3.0, 몸에 트래커 3개, Index 컨트롤러 2개, 베이스스테이션 4개입니다. Quest Pro, Quest 3, Pico 4에서도 테스트했습니다. 다른 환경에서 쓰고 계시다면 어땠는지 알려 주세요.

이 문서는 번역본입니다. 최신 내용은 [영어 README](README.md)를 기준으로 합니다.

## 목차

* 언어
  * [English](README.md)
  * [한국어](README.ko.md)
  * [日本語](README.ja.md)
  * [简体中文](README.zh-CN.md)
* [모드](#모드)
* [다른 프로그램과 비교](#다른-프로그램과-비교): Calcium, Space Calibrator 2.0, LHSync
* [필요한 것](#필요한-것)
  * [Light Sync 지원 헤드셋](#light-sync-지원-헤드셋)
* [설치](#설치)
  * [Galaxy XR 또는 Quest Pro에서 Light Sync 사용](#galaxy-xr-또는-quest-pro에-설치)
  * [Pimax Dream Air에서 Light Sync 사용](#pimax-dream-air-slam에-설치)
* [보정](#보정)
* [문제 해결](#문제-해결)
* [Light Sync의 작동 방식](#light-sync의-작동-방식)
* [빌드](#빌드)
* [크레딧과 라이선스](#크레딧과-라이선스)

## 모드

**HMD 기준 (HMD Driven)** 이 제가 추천하는 모드입니다. 헤드셋은 자체 SLAM 포즈를 그대로 씁니다. 머리 트래커는 SLAM 공간과 Lighthouse 공간 사이의 오프셋을 측정하는 데만 쓰이고, 그 오프셋이 모든 Lighthouse 기기에 적용됩니다. 보정은 한 번만 하면 되고 드리프트가 없습니다. 헤드셋이 리센터되면 트래커가 한 번 튀었다가 바로 제자리를 찾습니다.

**Light Sync 기준 (Light Sync Driven)** (베타)은 같은 일을 머리 트래커와 보정 없이 합니다. 헤드셋의 트래킹 카메라가 베이스스테이션의 빛을 보고, SpaceSync가 그걸로 오프셋을 계산합니다. Galaxy XR, Quest Pro, Pimax Dream Air에서 작동합니다. [지원 헤드셋 목록](#light-sync-지원-헤드셋)과 [자세한 설명](#light-sync의-작동-방식)을 참고하세요.

**Lighthouse 기준 (Lighthouse Driven)** 은 SpaceOverride의 방식입니다. 드라이버가 헤드셋 자체 포즈를 버리고, 머리 트래커와 보정된 오프셋으로 포즈를 만듭니다. 스트리밍 앱이 SteamVR가 렌더링한 프레임을 그대로 보여 줄 때 좋습니다. 스트리밍 앱이 헤드셋 자체 트래킹으로 재투영한다면, 트래킹이 잠깐 끊긴 뒤 화면 전체가 몇 도 돌아간 채로 남고 시야 가장자리에 검은 테두리가 보일 수 있습니다. Galaxy XR, Vive Pro, Pico 4에서는 HMD 기준이 더 낫습니다.

**HMD 기준 + 트래커 없음 (HMD Driven + No Tracker)** 은 둘 다 없을 때 쓰는 대안입니다. 컨트롤러나 트래커를 머리에 대고 한 번 보정한 뒤 다시 내려놓습니다. 그 뒤로는 오프셋을 측정하는 것이 없어서 드리프트가 생깁니다. 설정의 정렬 유지(Stay Aligned)는 리센터를 따라가고 허리 트래커로 드리프트를 늦춰 주지만, 머리 트래커를 대신하지는 못합니다. Beat Saber 한 시간은 괜찮아도 VRChat에서 밤을 새우기에는 부족합니다.

HMD 기준과 Lighthouse 기준은 같은 보정을 쓰기 때문에, 다시 보정하지 않고 바꿀 수 있습니다.

## 다른 프로그램과 비교

**Calcium**은 일부러 천천히 보정합니다. 그래서 크게 리센터되면 다시 맞을 때까지 1분 넘게 걸릴 수 있습니다. SpaceSync는 보통 0.1초 정도면 됩니다. 트래커와 컨트롤러의 지연도 보상합니다.

**Space Calibrator 2.0**은 시간이 지나면 드리프트가 생기고 정밀도가 훨씬 떨어집니다. 같은 움직임과 머리 트래커로 돌린 제 시뮬레이션에서 손 위치가 6~9 cm 어긋났습니다. SpaceSync는 약 1 cm였습니다.

**LHSync**는 Light Sync처럼 헤드셋 카메라를 씁니다. 다른 두 사람과 함께 둘 다 테스트했는데, Light Sync가 약 4배 더 정밀했습니다. Light Sync는 Galaxy XR와 Pimax Dream Air에서도 작동합니다.

## 필요한 것

* Lighthouse 환경

* 자체 위치 트래킹(SLAM)이 있는 헤드셋. PICO Connect, Virtual Desktop, ALVR, Steam Link, VIVE Hub, DisplayPort 헤드셋(Pimax, PSVR2, Reverb G2) 모두 작동할 겁니다

* 헤드셋에 단단히 고정한 트래커 1개. Vive Tracker 3.0이 아주 좋습니다. Tundra는 Lighthouse 기준에서는 떨리지만 HMD 기준에서는 괜찮습니다

### Light Sync 지원 헤드셋

Light Sync에는 머리 트래커 대신 다음 헤드셋 중 하나가 필요합니다.

* **Samsung Galaxy XR:** KernelSU 루팅과 SpaceSync 앱

* **Meta Quest Pro:** Magisk 루팅과 SpaceSync 앱

* **Pimax Dream Air (SLAM):** Windows와 Pimax Play. 루팅과 앱은 필요 없습니다. 아직 녹화 데이터로만 테스트했습니다

* **Pimax Dream Air SE (SLAM):** Dream Air와 같지만 아직 아무도 테스트하지 않았습니다

그 밖의 SLAM 헤드셋은 모두 머리 트래커와 HMD 기준으로 쓸 수 있습니다.

SpaceSync는 헤드셋을 루팅해 주지 않습니다. 미리 루팅되어 있어야 합니다. Galaxy XR와 Quest Pro는 PC와 같은 네트워크에 있어야 합니다.

베이스스테이션은 2.0 또는 1.0이 2개 이상 필요하고, 헤드셋이 가끔 볼 수 있어야 합니다. 1.0은 새로 추가된 기능이라 시뮬레이션과 베이스스테이션 3개의 녹화 데이터로만 테스트했습니다. 1.0이 2개뿐이라면 SpaceSync가 찾는 동안 트래킹되는 기기를 들고 있거나 착용하세요. 카메라에는 둘이 똑같이 보여서, 구분할 방법이 그것뿐입니다.

## 설치

SteamVR를 닫고 [릴리스](https://github.com/shinyflvre/OpenVR-SpaceSync/releases)에서 받은 `SpaceSync_Installer.exe`를 실행한 뒤 SteamVR를 다시 시작하세요. Space Calibrator, Calcium, LHSync는 꺼 두세요. 같은 기기를 두고 서로 충돌합니다.

머리 트래커가 있다면 바로 [보정](#보정)하면 됩니다. Light Sync를 쓴다면 계속 읽어 주세요.

### Galaxy XR 또는 Quest Pro에 설치

헤드셋용 앱은 SpaceSync에 들어 있습니다. USB 케이블은 한 번만 필요합니다.

1. 헤드셋에서 개발자 모드와 USB 디버깅을 켭니다.
   * Galaxy XR: 설정에서 빌드 번호를 일곱 번 누릅니다. 그러면 개발자 옵션에 USB 디버깅 스위치가 생깁니다.
   * Quest Pro: 휴대폰의 Meta Horizon 앱에서 개발자 모드를 켭니다.

2. 헤드셋을 케이블로 PC에 연결합니다. 헤드셋을 쓰고 USB 디버깅을 허용합니다.

3. PC의 SpaceSync에서 **설정**을 열고 **Light Sync 기준**을 선택합니다. 단계를 안내하는 창이 열립니다. **설치**를 누르세요. 대신 **헤드셋 찾기**가 보이면 그것을 먼저 누릅니다. 그러면 SpaceSync가 헤드셋과 통신하는 데 필요한 adb를 Google에서 내려받습니다.

4. 헤드셋을 쓰고 SteamVR을 실행합니다. Light Sync는 SteamVR이 실행 중일 때만 작동합니다. 그다음 SpaceSync 앱에서 **시작**을 누르고, KernelSU나 Magisk가 물으면 루트 권한을 허용합니다. Magisk는 10초만 기다립니다. 놓쳤다면 Magisk 앱의 슈퍼유저에서 SpaceSync를 켜고 시작을 다시 누르세요.

5. 양쪽에 같은 여섯 자리 코드가 표시됩니다. 헤드셋에서 확인합니다.

이제 케이블을 빼도 됩니다. 앞으로는 SpaceSync가 네트워크로 알아서 연결합니다.

**케이블 없이:** 헤드셋의 개발자 옵션에서 무선 디버깅을 열고 **페어링 코드로 기기 페어링**을 누릅니다. SpaceSync가 이를 감지하고 코드를 묻습니다. 그다음 **설치**를 누르면 됩니다. 아무것도 나타나지 않으면 케이블을 쓰세요.

**직접 설치:** 앱은 SpaceSync 설치 폴더(보통 `C:\Program Files\SpaceSync`)의 `headset\SpaceSync.apk`입니다. SideQuest나 `adb install -r SpaceSync.apk`로 설치하세요.

**업데이트:** PC의 SpaceSync를 업데이트해서 헤드셋의 앱과 달라지면 헤드셋을 연결하고 같은 창을 다시 여세요. 설치 대신 **업데이트**가 나타납니다. 다시 페어링할 필요는 없습니다.

Quest Pro 지원은 새로 추가되어 아직 많이 테스트하지 못했습니다.

### Pimax Dream Air (SLAM)에 설치

1. Windows 설정에서 **개인 정보 및 보안 > 카메라**로 가서 데스크톱 앱의 카메라 사용을 허용합니다. 이 헤드셋의 트래킹 카메라는 웹캠처럼 PC에 연결되어 있습니다.

2. Pimax Play와 SteamVR를 시작한 다음 SpaceSync를 엽니다.

3. **설정**을 열고 **Light Sync 기준**을 선택합니다. 헤드셋에 설치할 것도, 페어링할 것도 없습니다.

Index 컨트롤러를 쓴다면 Pimax 컨트롤러는 꺼 두세요. 켜져 있으면 Index 컨트롤러가 SteamVR에 나타나지 않습니다.

## 보정

Light Sync에는 필요 없습니다. 헤드셋을 쓰고 방을 둘러보면서 원에 정렬됨이 표시될 때까지 기다리면 됩니다.

다른 모드는 이렇게 합니다.

1. 트래커를 헤드셋에 고정합니다. 움직이면 안 됩니다. 위치가 바뀌면 다시 보정해야 합니다.

2. SpaceSync(데스크톱 창 또는 SteamVR 대시보드)를 열고 큰 원을 누릅니다.

3. 트래커가 여러 개면 먼저 머리를 움직여 달라고 합니다. 헤드셋에 달린 트래커를 찾기 위해서입니다. 이 단계를 건너뛰려면 시작하기 전에 원 아래 목록에서 트래커를 고르세요. 트래커를 흔들면 해당 항목이 빛납니다. HMD 기준 + 트래커 없음 모드에서는 컨트롤러도 목록에 나옵니다.

4. 안내를 따라 왼쪽, 정면, 오른쪽, 정면, 위, 정면, 아래, 정면을 봅니다. 부드럽게 천천히 움직이세요. 익숙하다면 안내보다 빨리 해도 됩니다.

5. 끝입니다. 프로필은 자동으로 저장되고 드라이버는 백그라운드에서 계속 작동합니다. SteamVR를 다시 시작해도 유지됩니다.

결과가 어색하면 설정에서 보정 속도를 더 느리게 바꾸고 다시 하세요. 보통은 느림이 좋습니다.

## 문제 해결

화면이 왜 움직였는지 알고 싶다면 **로그** 탭을 여세요. 플레이하는 동안에도 로그가 계속 갱신되고, 검색은 파일 전체를 대상으로 합니다. **복사**를 누르면 최신 5,000줄이, 검색 중에는 일치하는 줄만 복사됩니다. [이슈](https://github.com/shinyflvre/OpenVR-SpaceSync/issues)를 올릴 때 텍스트 파일에 붙여 넣어 첨부해 주세요.

파일 자체는 **폴더 열기**로 찾을 수 있습니다. SteamVR 폴더의 `spacesync_driver.log`이며, 보통 `C:\Program Files (x86)\Steam\steamapps\common\SteamVR\`에 있습니다.

### 일반

**SpaceSync 드라이버가 로드되지 않음.** SteamVR가 실행 중이어야 하고, SteamVR 설정 > 시작/종료 > 애드온 관리에서 SpaceSync가 켜져 있어야 합니다.

**드라이버와 앱의 버전이 다릅니다.** SteamVR를 다시 시작하세요. 그래도 나오면 설치 프로그램을 다시 실행하세요.

**트래킹이 잠깐 끊긴 뒤 화면이 돌아가 있거나, 검은 테두리가 보이거나, 손이 앞에 없습니다.** HMD 기준으로 바꾸세요.

**머리를 빨리 돌리면 트래커가 흔들립니다.** 1초 정도 가만히 있으면 안정됩니다. 정렬은 머리가 차분히 움직이는 몇 초 동안의 평균으로 계산됩니다.

**컨트롤러가 튀었다가 제자리로 돌아옵니다.** 헤드셋이 리센터되거나 위치를 다시 찾을 때는 정상입니다. 정렬이 따라가는 과정입니다 (로그의 `Drift jump compensated`).

**헤드셋이 리센터되지 않았는데 전부 튑니다.** SteamVR가 베이스스테이션 위치를 옮겼을 가능성이 큽니다. 베이스스테이션 고정을 켜세요. OpenHouse를 쓴다면 OpenHouse가 직접 처리하므로 필요 없습니다.

**트래커가 떨리거나 늦게 따라옵니다.** 둘 다 스무딩 탭에 있습니다. 떨림에는 25 % 정도부터 시작하면 좋고, 더 올리면 지연도 늘어납니다. 지연 보상의 기본값은 40 %입니다.

**머리 트래커가 움직인 것 같다고 나옵니다.** 작은 움직임은 드라이버가 알아서 보정합니다. 몇 도나 몇 cm를 넘으면 이 경고가 나옵니다. 새로 보정하는 것이 가장 확실합니다.

**베이스스테이션 탭에 베이스스테이션이 나오지 않습니다.** 전원 제어에는 Bluetooth LE가 필요하고 2.0에서만 작동합니다. Oyasumi 같은 프로그램이 막고 있을 수도 있습니다.

### Light Sync

**헤드셋에 "PC를 찾을 수 없음"이 나옵니다.** SteamVR를 시작하세요. 찾는 일은 드라이버가 하기 때문에 SpaceSync 창만으로는 부족합니다. SteamVR가 실행 중이라면 둘이 같은 네트워크에 있는지 확인하세요.

**연결되었는데 "헤드셋을 기다리는 중"이 나옵니다.** SteamVR가 헤드셋 포즈를 받지 못하고 있습니다. 헤드셋을 쓰고 스트리밍을 시작하세요. 헤드셋이 두 개라면 스트리밍 앱이 SpaceSync 앱을 실행 중인 헤드셋에 연결되어 있는지 확인하세요.

**베이스스테이션을 계속 찾기만 합니다.** 방을 천천히 둘러보고, 컨트롤러나 트래커를 하나 켜 두세요. 없으면 SteamVR가 베이스스테이션 위치를 모릅니다. 베이스스테이션 바로 옆의 밝은 조명에 가려질 수도 있습니다.

**"베이스스테이션 배치가 서로 맞지 않습니다".** SteamVR 룸 설정을 다시 하세요.

**"헤드셋의 SpaceSync 버전이 다릅니다".** 헤드셋을 연결하고 업데이트를 누르세요.

**"다른 정렬 프로그램이 로드되어 있습니다".** LHSync가 아직 켜져 있습니다. SteamVR 애드온에서 끄고 SteamVR를 다시 시작하세요.

**카메라를 사용할 수 없습니다.** Pimax에서는 Pimax Play를 시작하고 Windows의 카메라 권한을 확인하세요. 다른 헤드셋에서는 SpaceSync 앱이 이유를 보여 줍니다. 대부분 루트 권한이 없어서입니다.

## Light Sync의 작동 방식

베이스스테이션은 적외선 레이저로 방을 훑습니다. 눈에는 보이지 않지만 SLAM 헤드셋의 트래킹 카메라에는 보입니다. 노출이 아주 짧은 사진에서는 레이저가 카메라에 닿을 때마다 베이스스테이션이 작고 밝은 점으로 나타납니다.

헤드셋의 SpaceSync 앱이 그 점을 찾아 위치와 시각을 PC로 보냅니다. Pimax에서는 드라이버가 카메라를 직접 읽습니다. 2.0은 베이스스테이션마다 회전 속도가 달라서, 점이 나타난 시각으로 어느 것인지 알 수 있습니다. 1.0은 모두 같은 속도로 돌기 때문에 방의 배치를 보고 알아내야 합니다. 조명과 반사광은 그 타이밍을 따르지 않으므로 걸러집니다.

SteamVR는 베이스스테이션이 어디 있는지 이미 알고 있습니다. 여기에 카메라로 본 방향과 헤드셋의 SLAM 포즈를 더하면, 드라이버가 두 공간의 관계를 계산할 수 있습니다. 그다음은 HMD 기준과 같습니다. 오프셋이 모든 Lighthouse 기기에 적용됩니다. 플레이하는 동안 계속 측정하고, 보이는 베이스스테이션이 없으면 마지막 정렬을 유지합니다.

카메라 이미지는 저장하거나 보내지 않습니다. 헤드셋 밖으로 나가는 것은 점 데이터뿐이고, 암호화되어 페어링한 PC로만 갑니다.

루팅이 필요한 이유는 Android가 일반 앱에 트래킹 카메라를 열어 주지 않기 때문입니다.

Light Sync가 켜져 있는 동안 다른 모드와 베이스스테이션 고정은 꺼집니다. **끄기**를 누르면 전에 쓰던 모드로 돌아갑니다.

카메라를 읽는 방법은 [Galaxy XR](App%20Module/GalaxyXR)와 [Quest Pro](App%20Module/Meta%20Quest%20Pro) 문서에 있습니다(영어). 다른 헤드셋을 추가하고 싶다면 [LightSyncReadme.md](LightSyncReadme.md)를 보세요(영어).

## 빌드

C++ 워크로드가 포함된 Visual Studio(CMake와 Ninja 포함), Vulkan SDK, NSIS가 필요합니다.

```
build.bat            구성, 빌드, 복사, 설치 프로그램 생성

build.bat nopack     빌드와 복사만

build.bat clean      빌드 폴더를 먼저 비우기
```

버전 번호는 `build.bat` 위쪽의 `VERSION` 줄에서 정합니다. 앱, `spacesync_driver.log`, 설치 프로그램에 표시됩니다.

설치 프로그램은 `dev-resources\SpaceSync_Installer.exe`에 생성됩니다. Git 서브모듈이 없으면 자동으로 받습니다.

`build.bat`은 헤드셋용 앱도 빌드해서 설치 프로그램에 넣습니다. 필요한 도구는 [App Module/GalaxyXR](App%20Module/GalaxyXR)에 있습니다. 그 도구가 없어도 설치 프로그램은 만들어지지만, 헤드셋에 앱을 설치할 수는 없습니다.

Linux에서는 `./build.sh`를 실행하고, 바로 설치하려면 `./build.sh install`을 실행하세요. CMake, Ninja, GCC 13 이상, Vulkan 헤더와 로더, zlib, D-Bus가 필요합니다. SteamVR에서만 작동하며 Pimax용 Light Sync는 없습니다.

## 크레딧과 라이선스

* Nyabsi: 이 포크의 기반인 OpenVR SpaceOverride.

* pushrax (tach): OpenVR SpaceCalibrator, 보정 계산과 드라이버 후킹 아이디어.

* bd_, ArcticFox8515, hyblocker: 머리 트래커를 이용한 연속 보정이 맞는 방향이라는 것을 보여 주었습니다.

* CreoleVR: QuestLHSync와 [LHSync](https://github.com/LHSync/LHSync). 헤드셋 카메라로 베이스스테이션을 볼 수 있다는 것을 보여 주었습니다. Light Sync의 스윕 평면 공식도 여기서 왔습니다 (MIT).

* YusufOzmen01: 첫 Quest Pro 버전, 베이스스테이션 1.0 지원, Linux 버전.

* Loup Vaillant: 헤드셋과 PC 사이의 연결을 암호화하는 Monocypher.

* 글꼴: Manrope와 JetBrains Mono, 둘 다 SIL Open Font License.

AGPLv3 라이선스입니다. [LICENSE](LICENSE)를 참고하세요. 원본 프로젝트의 `1cc0583`까지의 커밋은 MIT입니다. [LICENSE.MIT](LICENSE.MIT)를 참고하세요.
