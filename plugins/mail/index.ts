// Mail plugin (D-064): read-only IMAP over TLS (zero external dependencies, node:tls), multi-account, unread count + last sender/subject.
import { execFile } from "node:child_process";
import { existsSync } from "node:fs";
import { homedir } from "node:os";
import { connect as tlsConnect, type ConnectionOptions } from "node:tls";
import { promisify } from "node:util";
import type { DeckPultPlugin, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";

const execFileAsync = promisify(execFile);

export interface ImapAccount {
  id: string;
  host: string;
  port: number;
  user: string;
  password: string;
  mailbox?: string;
  rejectUnauthorized?: boolean;
}

export interface InboxSummary {
  unread: number;
  total: number;
  lastFrom: string;
  lastSubject: string;
}

/** Far more than the answers to our few commands take. */
const MAX_ANSWER_BYTES = 1024 * 1024;

function imapQuote(s: string): string {
  // A line break would end the command, and what follows would be a command of its own.
  if (/[\r\n\0]/.test(s)) throw new Error("a line break in the account's user, password or mailbox");
  return `"${s.replace(/\\/g, "\\\\").replace(/"/g, '\\"')}"`;
}

/** Minimal read-only IMAP4rev1 over TLS client: LOGIN -> STATUS -> FETCH latest header -> LOGOUT. */
export async function imapFetchSummary(account: ImapAccount, timeoutMs = 10_000): Promise<InboxSummary> {
  const mailbox = account.mailbox?.trim() || "INBOX";
  return new Promise((resolve, reject) => {
    const opts: ConnectionOptions = {
      host: account.host,
      port: account.port || 993,
      servername: account.host,
      rejectUnauthorized: account.rejectUnauthorized ?? true,
    };
    const socket = tlsConnect(opts);
    let buffer = "";
    let received = 0;
    let tagNum = 0;
    let settled = false;
    let pending: { tag: string; lines: string[]; ok: (lines: string[]) => void; fail: (e: Error) => void } | null = null;
    let greeted = false;
    let greetingResolve: (() => void) | null = null;

    const timer = setTimeout(() => {
      if (!settled) {
        settled = true;
        socket.destroy();
        reject(new Error("IMAP timeout"));
      }
    }, timeoutMs);

    const finish = (err: Error | null, res?: InboxSummary) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      socket.end();
      if (err) reject(err);
      else resolve(res!);
    };

    socket.on("error", (e) => finish(e));

    socket.on("data", (chunk) => {
      received += chunk.length;
      if (received > MAX_ANSWER_BYTES) {
        finish(new Error("the IMAP server sent too much"));
        socket.destroy();
        return;
      }
      buffer += chunk.toString("utf8");
      while (true) {
        const idx = buffer.indexOf("\r\n");
        if (idx < 0) break;
        const line = buffer.slice(0, idx);
        buffer = buffer.slice(idx + 2);
        if (!greeted) {
          greeted = true;
          greetingResolve?.();
          continue;
        }
        if (pending) {
          if (line.startsWith(`${pending.tag} `)) {
            const p = pending;
            pending = null;
            if (line.startsWith(`${p.tag} OK`)) p.ok(p.lines);
            // Not the server's text: it may name the account, and errors end up in the log.
            else p.fail(new Error(`IMAP server answered ${line.split(" ")[1] ?? "nothing"}`));
          } else {
            pending.lines.push(line);
          }
        }
      }
    });

    function waitGreeting(): Promise<void> {
      return greeted ? Promise.resolve() : new Promise((r) => (greetingResolve = r));
    }

    function cmd(command: string): Promise<string[]> {
      return new Promise((ok, fail) => {
        const tag = `A${++tagNum}`;
        pending = { tag, lines: [], ok, fail };
        socket.write(`${tag} ${command}\r\n`);
      });
    }

    void (async () => {
      try {
        await waitGreeting();
        await cmd(`LOGIN ${imapQuote(account.user)} ${imapQuote(account.password)}`);
        const statusLines = await cmd(`STATUS ${imapQuote(mailbox)} (MESSAGES UNSEEN)`);
        const joined = statusLines.join(" ");
        const unseenMatch = /UNSEEN\s+(\d+)/i.exec(joined);
        const msgMatch = /MESSAGES\s+(\d+)/i.exec(joined);
        const unread = unseenMatch ? Number(unseenMatch[1]) : 0;
        const total = msgMatch ? Number(msgMatch[1]) : 0;

        let lastFrom = "";
        let lastSubject = "";
        if (total > 0) {
          await cmd(`EXAMINE ${imapQuote(mailbox)}`);
          const fetchLines = await cmd(`FETCH ${total} (BODY.PEEK[HEADER.FIELDS (FROM SUBJECT)])`);
          for (const l of fetchLines) {
            if (/^From:/i.test(l)) lastFrom = l.replace(/^From:\s*/i, "").trim();
            if (/^Subject:/i.test(l)) lastSubject = l.replace(/^Subject:\s*/i, "").trim();
          }
        }
        try {
          await cmd("LOGOUT");
        } catch {
          // ignore logout close race
        }
        finish(null, { unread, total, lastFrom, lastSubject });
      } catch (e) {
        finish(e instanceof Error ? e : new Error(String(e)));
      }
    })();
  });
}

export interface MailDriver {
  fetchSummary(account: ImapAccount): Promise<InboxSummary>;
  openMailClient(appName?: string): Promise<void>;
}

const APP_FOLDERS = ["/Applications", "/System/Applications", `${homedir()}/Applications`];

/**
 * An installed app by its name. A path is no name: opening an app runs its code, and one that the user did not install
 * needs an approval that plugins cannot ask for (D-034).
 */
export function mailAppPath(name = "Mail", folders = APP_FOLDERS): string {
  const file = name.endsWith(".app") ? name : `${name}.app`;
  const found = /[/\0]/.test(name) ? undefined : folders.map((f) => `${f}/${file}`).find((p) => existsSync(p));
  if (!found) throw new Error("no installed app with that name");
  return found;
}

const defaultDriver: MailDriver = {
  fetchSummary: (a) => imapFetchSummary(a),
  async openMailClient(appName) {
    if (process.platform === "darwin") {
      await execFileAsync("/usr/bin/open", ["-a", mailAppPath(appName || "Mail")]);
    } else if (process.platform === "win32") {
      await execFileAsync("cmd.exe", ["/c", "start", "", "mailto:"]);
    }
  },
};

export const MAIL_MANIFEST: PluginManifest = {
  id: "mail",
  name: "plugin.mail.name",
  version: "0.5.0",
  description: "plugin.mail.desc",
  actions: [
    {
      id: "inbox",
      name: "plugin.mail.action.inbox.name",
      description: "plugin.mail.action.inbox.desc",
      isWidget: true,
      params: [
        { key: "accountId", label: "plugin.mail.action.inbox.param.accountId.label", type: "text", placeholder: "plugin.mail.action.inbox.param.accountId.placeholder" },
      ],
    },
    {
      id: "open_mail",
      name: "plugin.mail.action.open_mail.name",
      description: "plugin.mail.action.open_mail.desc",
      params: [{ key: "app", label: "plugin.mail.action.open_mail.param.app.label", type: "text", placeholder: "plugin.mail.action.open_mail.param.app.placeholder" }],
    },
  ],
  settings: [
    { key: "host", label: "plugin.mail.setting.host.label", type: "text", placeholder: "plugin.mail.setting.host.placeholder" },
    { key: "port", label: "plugin.mail.setting.port.label", type: "number", defaultValue: 993 },
    { key: "user", label: "plugin.mail.setting.user.label", type: "text", placeholder: "plugin.mail.setting.user.placeholder" },
    { key: "password", label: "plugin.mail.setting.password.label", type: "password" },
    { key: "extraAccountsJson", label: "plugin.mail.setting.extraAccountsJson.label", type: "textarea", placeholder: "plugin.mail.setting.extraAccountsJson.placeholder" },
  ],
};

export function accountsFromSettings(settings: Record<string, unknown>): ImapAccount[] {
  const out: ImapAccount[] = [];
  const host = String(settings.host ?? "").trim();
  const user = String(settings.user ?? "").trim();
  const password = String(settings.password ?? "");
  if (host && user && password) {
    out.push({ id: "default", host, port: Number(settings.port ?? 993) || 993, user, password });
  }
  const extraRaw = String(settings.extraAccountsJson ?? "").trim();
  if (extraRaw) {
    try {
      const parsed = JSON.parse(extraRaw);
      if (Array.isArray(parsed)) {
        for (const item of parsed) {
          if (item && typeof item === "object" && item.host && item.user && item.password) {
            out.push({
              id: String(item.id || `acc-${out.length + 1}`),
              host: String(item.host),
              port: Number(item.port ?? 993) || 993,
              user: String(item.user),
              password: String(item.password),
              mailbox: item.mailbox ? String(item.mailbox) : undefined,
            });
          }
        }
      }
    } catch {
      // ignore invalid extra JSON
    }
  }
  return out;
}

export function createMailPlugin(driver: MailDriver = defaultDriver): DeckPultPlugin {
  const tiles = new Map<string, KeyActionEvent>();
  let ctxRef: PluginContext | null = null;
  let timer: ReturnType<typeof setInterval> | undefined;

  async function refreshAll() {
    if (!ctxRef || tiles.size === 0) return;
    const accounts = accountsFromSettings(ctxRef.getSettings());
    if (accounts.length === 0) return;
    const summaries = new Map<string, InboxSummary>();
    for (const acc of accounts) {
      try {
        summaries.set(acc.id, await driver.fetchSummary(acc));
      } catch (e) {
        ctxRef.log("warn", `IMAP ${acc.id} failed: ${e instanceof Error ? e.message : String(e)}`);
      }
    }
    for (const ev of tiles.values()) {
      const filterId = String(ev.params.accountId ?? "").trim();
      let unread = 0;
      let latestLabel = "";
      for (const [id, sum] of summaries) {
        if (filterId && id !== filterId) continue;
        unread += sum.unread;
        if (!latestLabel && (sum.lastSubject || sum.lastFrom)) {
          latestLabel = (sum.lastSubject || sum.lastFrom).slice(0, 47);
        }
      }
      ctxRef.setTile({
        deviceId: ev.deviceId,
        pageId: ev.pageId,
        keyId: ev.keyId,
        valueText: unread > 0 ? ctxRef.t("plugin.mail.tile.unread", { n: unread }) : "0",
        ...(latestLabel ? { label: latestLabel } : {}),
      });
    }
  }

  return {
    manifest: MAIL_MANIFEST,
    onStart(ctx) {
      ctxRef = ctx;
      timer = setInterval(() => void refreshAll(), 60_000);
    },
    onStop() {
      clearInterval(timer);
    },
    async onSettingsChanged() {
      await refreshAll();
    },
    async onWillAppear(_ctx, ev) {
      if (ev.actionId === "inbox") {
        tiles.set(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`, ev);
        await refreshAll();
      }
    },
    onWillDisappear(_ctx, ev) {
      tiles.delete(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`);
    },
    async onKeyDown(_ctx, ev) {
      if (ev.actionId === "inbox" || ev.actionId === "open_mail") {
        await driver.openMailClient(String(ev.params.app ?? "").trim() || undefined);
      }
    },
  };
}
