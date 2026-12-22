import { execFileSync } from "node:child_process";
import { mkdirSync, mkdtempSync, readFileSync, rmSync } from "node:fs";
import type { AddressInfo } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { createServer, type Server, type TLSSocket } from "node:tls";
import { afterAll, beforeAll, describe, expect, test } from "vitest";
import { imapFetchSummary, mailAppPath, type ImapAccount } from "../../plugins/mail/index.js";

const folder = mkdtempSync(join(tmpdir(), "deckpult-mail-"));
let cert: { key: Buffer; cert: Buffer };
const servers: Server[] = [];

beforeAll(() => {
  const key = join(folder, "key.pem");
  const crt = join(folder, "cert.pem");
  execFileSync("openssl", ["req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=localhost", "-keyout", key, "-out", crt], { stdio: "ignore" });
  cert = { key: readFileSync(key), cert: readFileSync(crt) };
});
afterAll(() => {
  servers.forEach((s) => s.close());
  rmSync(folder, { recursive: true, force: true });
});

/** A mail server that answers each command line with `answer`; the lines it got are in `lines`. */
async function mailServer(answer: (command: string, socket: TLSSocket) => string) {
  const lines: string[] = [];
  const server = createServer(cert, (socket) => {
    socket.on("error", () => undefined);
    socket.write("* OK ready\r\n");
    socket.on("data", (chunk) => {
      for (const line of chunk.toString().split("\r\n").filter(Boolean)) {
        lines.push(line);
        const [tag, ...command] = line.split(" ");
        socket.write(`${answer(command.join(" "), socket)}${tag} OK\r\n`);
      }
    });
  });
  servers.push(server);
  await new Promise<void>((r) => server.listen(0, "127.0.0.1", r));
  const account: ImapAccount = {
    id: "a", host: "localhost", port: (server.address() as AddressInfo).port, user: "me", password: 'a"b\\c', rejectUnauthorized: false,
  };
  return { lines, account };
}

const answers = (command: string) =>
  command.startsWith("STATUS") ? "* STATUS INBOX (MESSAGES 7 UNSEEN 2)\r\n" : command.startsWith("FETCH") ? "From: Ann\r\nSubject: Hi\r\n" : "";

describe("Mail over IMAP", () => {
  test("reads the counts and the last message, and quotes what it sends", async () => {
    const { lines, account } = await mailServer(answers);
    expect(await imapFetchSummary(account)).toEqual({ unread: 2, total: 7, lastFrom: "Ann", lastSubject: "Hi" });
    expect(lines[0]).toBe('A1 LOGIN "me" "a\\"b\\\\c"');
  });

  test("a line break in an account cannot add a command", async () => {
    const { lines, account } = await mailServer(answers);
    for (const bad of [{ user: 'me"\r\nX DELETE INBOX' }, { password: "p\nX" }, { mailbox: "INBOX\r\nX DELETE INBOX" }]) {
      await expect(imapFetchSummary({ ...account, ...bad })).rejects.toThrow("line break");
    }
    expect(lines.filter((l) => !l.includes(" LOGIN "))).toEqual([]);
  });

  test("a certificate nobody vouches for is refused", async () => {
    const { lines, account } = await mailServer(answers);
    await expect(imapFetchSummary({ ...account, rejectUnauthorized: undefined })).rejects.toThrow();
    expect(lines).toEqual([]);
  });

  test("a server that never stops sending is cut off", async () => {
    const { account } = await mailServer((_command, socket) => {
      const more = () => socket.destroyed || socket.write("x".repeat(64 * 1024), () => setImmediate(more));
      more();
      return "";
    });
    await expect(imapFetchSummary(account)).rejects.toThrow("too much");
  });
});

test("the mail app is an installed one, given by its name", () => {
  const apps = join(folder, "Applications");
  mkdirSync(join(apps, "Spark.app"), { recursive: true });
  mkdirSync(join(folder, "Evil.app"));
  expect(mailAppPath("Spark", [apps])).toBe(`${apps}/Spark.app`);
  expect(mailAppPath("Spark.app", [apps])).toBe(`${apps}/Spark.app`);
  for (const bad of ["../Evil", join(folder, "Evil.app"), "Missing"]) expect(() => mailAppPath(bad, [apps])).toThrow("no installed app");
});
