# Tuya local keys without a developer account

Research of 2026-12-22, for a decision by Oleh. Nothing was built, no account was used and no request was sent to Tuya's login.

**Question.** D-067 needs each lamp's local key. Today a user gets it through a free Tuya developer account, which is a barrier. Can DeckPult use the QR
login with the Smart Life app instead?

## Recommendation

1. **Do not ship the QR login with Home Assistant's client id.** It works, but DeckPult would present itself to Tuya as Home Assistant.
2. **Ask Tuya for a client id of DeckPult's own**, and build the QR login if they give one. A draft is at the end.
3. **Until then keep what there is:** Matter first, then the developer account wizard, then typing in a key the user already has.

What the QR login would save is the developer account. It would not save LSC users from moving their lamps to Smart Life.

## Findings

| Question | Answer | How sure |
|---|---|---|
| Does it work today? | Yes. Home Assistant's own Tuya integration logs in this way [1], and users of a key tool built on it report success up to autumn 2026 [2]. | Reported by others, not tried here |
| Does it give the local key? | Yes. The device list of Tuya's SDK carries `local_key`; tuya-local reads it from there [3]. | Read in the code |
| How reliable is it? | On 2–4 March 2026 the Tuya Smart app refused the login for many users until Tuya changed something; Smart Life went on working for several of them [4]. | Reported by users |
| Whose client id? | Home Assistant's: `HA_…` with the schema `haauthorize`, in its public source [1]. The key tool [2], tuya-local [3] and several other projects use the same one. Homey's app keeps its own id outside its source, with the same schema [5]. | Read in the code |
| Can a project get its own? | No self-service way found. That Homey has one suggests Tuya gives them out. Another deck project has drafted such a request, not yet sent when read [6]. | Inference |
| Do Tuya's terms allow it? | **Not settled.** See below. | Open |
| Does it work with LSC Smart Connect? | No sign that it does. Only Smart Life and Tuya Smart are documented [7]; other brands' Tuya apps answer that the designated app must be used [8]. | No test with the LSC app itself found |

### How it works

The user types the "User Code" from Smart Life (Me → Settings → Account and Security) and scans a QR code with the same app. The program gets
a login for the account, asks for the list of devices and finds the keys in it. Two requests start the login; the ones after it are signed and encrypted.

### LSC lamps

They would have to be removed from LSC Smart Connect and added to Smart Life. Homey tells its users the same [9]. Pairing again gives a lamp a new key, so
scenes and timers in the LSC app are lost for it. Our wizard needs the same move today, so the QR login makes this neither better nor worse.

### Terms

- Tuya's SDK is under the MIT licence [10]. That covers its code. It says nothing about using a client id given to another project.
- The Tuya terms that could be read [11][12] have no clause about client ids of other applications, neither allowing nor forbidding it. The app terms do
  forbid trying to reach server data without authorization. Whether that applies when the user agrees but the program uses
  another project's id is a question for a lawyer or for Tuya.
- The official way for third parties, "Device Data Sharing" under the EU Data Act, is for verified companies in the EU and is a paid service [13].
  It does not fit a free project of one person.

### Why not use Home Assistant's id anyway

- The user would be asked to trust "Home Assistant" while using DeckPult (as the authors of [6] describe it; not seen here).
- Tuya or Home Assistant can change or block the id at any time, and every DeckPult user would lose the feature at once.
- If Tuya acted against misuse of it, Home Assistant's users would be hurt.
- The login gives access to the whole account, not only to lamps. DeckPult would have to fetch the keys once and throw the login away, as it does with the
  developer account data now.

## Options

| | For the user | Risk |
|---|---|---|
| A. As today | Developer account, about ten steps, once | None new |
| **B. Own client id, then QR login (recommended)** | User Code and one scan | Tuya may refuse or not answer |
| C. QR login with Home Assistant's id now | Same as B, at once | See above |
| D. Point to an existing key tool in the help | A second program to install | Same id as C, but the user's own choice |

B needs an exception to "no cloud" only as far as D-067 already has one: the cloud is asked for keys once, never for switching.

## Draft request to Tuya

To be sent by Oleh, for example as a support ticket on the Tuya Developer Platform.

> I am an individual developer of DeckPult, a free and open-source (GPL-3.0) controller with a touch screen for the desk. It controls lamps over the local
> network. To get the local keys, my users need a developer account today. I would like to offer the QR login of your tuya-device-sharing-sdk instead.
> Could you give the project its own client_id and schema? The login would be used once, to read the user's device list; no commands go through your
> cloud. Would the login also work from brand apps such as LSC Smart Connect? If the id must not be in public source code, please tell me how it may be used.

## Sources

Read on 2026-12-22.

1. Home Assistant, Tuya integration: [const.py](https://github.com/home-assistant/core/blob/dev/homeassistant/components/tuya/const.py), [config_flow.py](https://github.com/home-assistant/core/blob/dev/homeassistant/components/tuya/config_flow.py)
2. tuya-local-key: [announcement and replies](https://community.home-assistant.io/t/get-tuya-local-key-via-smartlife-tuyasmart-qr-login-no-tuya-iot-developer-account/1018805), [article](https://developerinsider.co/get-tuya-local-key-without-tuya-iot-developer-portal/), [source](https://github.com/vineetchoudhary/tuya-local-key)
3. tuya-local: [cloud.py](https://github.com/make-all/tuya-local/blob/main/custom_components/tuya_local/cloud.py)
4. [home-assistant/core issue 164631](https://github.com/home-assistant/core/issues/164631)
5. Tuya app for Homey: [TuyaOAuth2Driver.ts](https://github.com/drenso/com.tuya2/blob/main/lib/TuyaOAuth2Driver.ts)
6. DroidDeck: [tuya-business-review.md](https://github.com/ggfto/DroidDeck/blob/main/docs/tuya-business-review.md)
7. Home Assistant: [Tuya documentation](https://www.home-assistant.io/integrations/tuya/)
8. [Forum: "Please use designated APP to login"](https://community.home-assistant.io/t/tuya-smart-life-please-use-designated-app-to-login/981251)
9. Homey: [LSC Smart Connect devices](https://homey.app/en-us/wiki/how-to-connect-lsc-smart-connect-devices-to-homey/)
10. [tuya-device-sharing-sdk](https://github.com/tuya/tuya-device-sharing-sdk)
11. [Terms of the Tuya developer platform](https://security.console.tuya.com/auth/policies/service)
12. [Tuya Terms of Use for the apps](https://developerapp.tuyaeu.com/protocol/193cc9e3ff80005d?lang=en)
13. Tuya: [Device Data Sharing](https://developer.tuya.com/en/docs/iot/device_data_sharing_usage?id=Kex4vski8ylak)
