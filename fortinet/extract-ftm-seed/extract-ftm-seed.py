#!/usr/bin/env python3
#
# This script supports Android and Sailfish OS.
#
# For Android connect the device to a PC with adb installed and run the script on the PC.
#   Needs adb autorization and root debugging.
#
# For Sailfish OS copy this script to the Sailfish OS device and run under devel-su.
#
#
# NO WARRANTY FOR LOST OR DESTROYED FORTITOKENS OR BURING PHONES!
# YOU HAVE BEEN WARNED!
#
#

import base64
import hashlib
import os
import sqlite3
import shutil
import subprocess
import urllib.parse

import xml.etree.ElementTree as ET


def dbg(s):
    if False:
       print("DEBUG: " + s)


def sha256(s):
    return hashlib.sha256(s.encode()).hexdigest()


def decrypt(cipher_base64, key):
    digest_hex = sha256(key)
    iv_hex = bytes([0]*16).hex()
    return subprocess.check_output(
        ["openssl", "enc", "-a", "-d", "-aes-256-cbc", "-K", digest_hex, "-iv", iv_hex],
        text=False,
        input=(cipher_base64.encode() + b"\n")).decode()


def parse_shared_prefs(f):
    root = ET.parse(f).getroot()
    return {
        el.get("name"): ({
            "boolean": lambda el: el.get("value") == "true",
            "int": lambda el: int(el.get("value")),
            "string": lambda el: el.text,
        })[el.tag](el)
        for el in root
        }


def get_accounts(db):
    try:
        cur = db.cursor()
        cur.execute("SELECT name, seed, otp_period, digits FROM Account WHERE type='totp';")
        yield from (dict(zip(["name", "seed", "otp_period", "digits"], row)) for row in cur)
    finally:
        if cur:
            cur.close()
        if db:
            db.close()


def ssaid_extract_device_id(ssaid_xml, app_id):
    import re
    ssaid_xml = re.sub(r"^\s*<\?xml.*?\?>", "", ssaid_xml, count=1)
    ssaid = ET.fromstring("<ssaid>"+ssaid_xml+"</ssaid>")
    settings = ssaid.find("settings")

    for setting in settings.findall("setting"):
        if setting.get("package") != app_id:
            continue
        return setting.get("value")


if __name__ == "__main__":
    app_id = "com.fortinet.android.ftm"
    is_sailfish = os.path.exists("/etc/sailfish-release")
    dir = os.path.join("/data/data", app_id)

    # check if root
    if is_sailfish:
        dbg("Sailfish OS detected")
        if 0 != os.getuid():
            raise RuntimeError("not root, cannot continue")
    else:
        if not shutil.which("adb"):
           raise RuntimeError("adb is not installed, cannot continue")
        if "0" != str(subprocess.run(["adb", "shell", "id", "-u"], capture_output=True, text=True).stdout).rstrip():
           raise RuntimeError("adb is not root (enable root debugging in developer options and run `adb root`), cannot continue")

    if not shutil.which("openssl"):
       raise RuntimeError("openssl is not installed, cannot continue")
    
    if is_sailfish and not os.access("/usr/sbin/appsupport-attach", os.X_OK):
       raise RuntimeError("Sailfish OS and no App Support but FortiToken, makes no sense... cannot continue")

    # update paths for sailfish (appsupport)
    if is_sailfish:
        dir = os.path.join("/home/.appsupport/instance/defaultuser", dir.lstrip("/"))

        # HACK, figure out BOOTCLASSPATH because it's not correctly set in appsupport-attach
        bootclasspath = subprocess.check_output(["/usr/sbin/appsupport-attach", "sh", "-c", "ps -A | awk '/init/||/zygote/{print $2}' | while read -r _pid; do tr '\\0' '\\n' </proc/$((_pid))/environ; done | grep '^BOOTCLASSPATH=' | head -1"]).decode()
        dbg("BOOTCLASSPATH: " + bootclasspath)

    dbg("app dir: %s" % (dir))
    db_file = os.path.join(dir, "databases", "FortiToken.db")
    shared_prefs_file = os.path.join(dir, "shared_prefs", "FortiToken_SharedPrefs_NAME.xml")

    # extract app's device ID
    ssaid_xml_path = "/data/system/users/0/settings_ssaid.xml"
    if is_sailfish:
        ssaid_cmd = ["/usr/sbin/appsupport-attach", "cat", ssaid_xml_path]
    else:
        ssaid_cmd = ["adb", "shell", "cat", ssaid_xml_path]
    ssaid_xml = subprocess.check_output(ssaid_cmd)
    if b"<setting " not in ssaid_xml:
        # it's abx, yay
        if is_sailfish:
            ssaid_cmd = ["/usr/sbin/appsupport-attach", "env", bootclasspath, "abx2xml", ssaid_xml_path, "-"]
        else:
            ssaid_cmd = ["adb", "shell", "abx2xml", ssaid_xml_path, "-"]
        ssaid_xml = subprocess.check_output(ssaid_cmd)

        if b"<setting " not in ssaid_xml:
            raise RuntimeError("failed to read settings_ssaid.xml")

    ssaid_xml = ssaid_xml.decode().strip()
    device_id = ssaid_extract_device_id(ssaid_xml, app_id)
    dbg("DEVICE_ID = %s" % (device_id))

    # parse shared_prefs
    if is_sailfish:
        # just read the file
        shared_prefs = parse_shared_prefs(shared_prefs_file)
    else:
        # do through adb
        with subprocess.Popen(["adb", "shell", "cat", shared_prefs_file], stdout=subprocess.PIPE, text=True) as proc:
            shared_prefs = parse_shared_prefs(proc.stdout)

    uuid = shared_prefs["UUID"]
    dbg("UUID = %s" % (uuid))
    serial = shared_prefs["SerialNumberPreAndroid9"]
    dbg("SERIAL = %s" % (serial))
    uuid_key = (device_id + serial[11:])

    # calculate decryption key
    decrypted_uuid = decrypt(uuid, uuid_key)
    seed_decrypt_key = uuid_key + decrypted_uuid

    # read and decrypt accounts
    if is_sailfish:
        accounts_db = sqlite3.connect(db_file)
    else:
        # copy remote DB into :memory:
        accounts_db = sqlite3.connect(":memory:")
        sql_script = subprocess.run(["adb", "shell", "sqlite3", db_file, ".dump"], capture_output=True, text=True).stdout
        cur = accounts_db.cursor()
        cur.executescript(sql_script)
        cur.close()
        del sql_script

    for account in get_accounts(accounts_db):
        acct_name = account["name"]
        dbg("account %s" % (acct_name))

        seed = account["seed"]
        dbg("SEED = %s" % (seed))
        totp_secret_raw = bytes.fromhex(decrypt(seed, seed_decrypt_key))
        totp_secret = base64.b32encode(totp_secret_raw).decode()

        label = urllib.parse.quote(acct_name)
        print("otpauth://totp/%s?secret=%s&digits=%u&period=%u" % (label, totp_secret, account["digits"], account["otp_period"]))
