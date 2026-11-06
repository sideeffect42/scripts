#!/usr/bin/python3

import argparse
import os
import shutil
import subprocess
import sys
import tarfile


def parse_args():
    parser = argparse.ArgumentParser()

    cmdgroup = parser.add_mutually_exclusive_group(required=False)

    cmdgroup.add_argument(
        "--files",
        action="store_const",
        const="files",
        dest="operation",
        help="List files contained in the update",
    )

    cmdgroup.add_argument(
        "--prereqs",
        action="store_const",
        const="prereqs",
        dest="operation",
        help="Show prerequisites",
    )

    cmdgroup.add_argument(
        "--lku-capable",
        action="store_const",
        const="lku_capable",
        dest="operation",
        help="Check whether the update is LKU capable",
    )

    cmdgroup.add_argument(
        "--requires-reboot",
        action="store_const",
        const="requires_reboot",
        dest="operation",
        help="Check whether the update requires a reboot",
    )

    cmdgroup.add_argument(
        "--info",
        action="store_const",
        const="info",
        dest="operation",
        help="Show update information",
    )

    cmdgroup.add_argument(
        "--apars",
        action="store_const",
        const="apars",
        dest="operation",
        help="Show APAR references",
    )

    cmdgroup.add_argument(
        "--description",
        action="store_const",
        const="description",
        dest="operation",
        help="Show description",
    )

    parser.add_argument(
        "-F",
        action="append",
        default=[],
        metavar="KEY",
        dest="filter_keys",
        help="Only display the specified key. May be specified multiple times. Only valid with --info and --files.",
    )

    parser.add_argument(
        "-r",
        action="store_true",
        dest="raw_output",
        help="In combination with -F, prints only the values, without the keys")

    parser.add_argument(
        "efix_file",
        metavar="FILE",
        help="Path to the .emgr.Z to parse")

    parser.set_defaults(operation="info")

    return parser.parse_args()


def extract_files(epkg_path, files):
    uncompress_bin = shutil.which("uncompress", path=os.pathsep.join(["/usr/local/bin", "/usr/bin", "/bin"]))
    if uncompress_bin is None:
        raise RuntimeError("uncompress binary not found")

    res = {}
    with open(epkg_path, "r") as f:
        with subprocess.Popen([uncompress_bin, "-c"], stdin=f, stdout=subprocess.PIPE) as proc:
            with tarfile.open(fileobj=proc.stdout, mode="r|") as tar:
                for member in tar:
                    name = member.name.removeprefix("./")
                    if member.isfile() and name in files:
                        f = tar.extractfile(member)
                        res[name] = f.read()
    return res


def efix_strtobool(s):
    return s.lower() == "yes"


def efix_apars(efix_path):
    files = extract_files(efix_path, ["aparref"])
    apars = files["aparref"].decode().rstrip()
    if apars.lower() == "none":
        return []
    return apars.splitlines()


def efix_description(efix_path):
    files = extract_files(efix_path, ["description"])
    return files["description"].decode().rstrip()


def efix_files(efix_path):
    files = extract_files(args.efix_file, ["ecfile"])
    efix_files = {}
    it = iter(files["ecfile"].decode().rstrip().splitlines())
    # skip headers
    for line in it:
        if not line:
            break
    # look for EFIX_FILE stanzas
    for line in it:
        if line.startswith("EFIX_FILE:"):
            # iterate over EFIX_FILE stanza
            meta = {}
            for line in it:
                if not line:
                    break
                meta.update((line.lstrip().split("=", 1),))
            if "TARGET_FILE" in meta:
                efix_files[meta["TARGET_FILE"]] = meta

    return efix_files


def efix_metadata(efix_path):
    files = extract_files(args.efix_file, ["ecfile"])
    meta = {}
    for line in files["ecfile"].decode().rstrip().splitlines():
        if not line:
            break
        meta.update((line.split("=", 1),))
    return meta


def efix_prereqs(efix_path):
    files = extract_files(args.efix_file, ["prereq"])
    prereqs = files["prereq"].decode().rstrip()
    if prereqs.upper() == "NO PREREQUISITES":
        return []
    return prereqs.splitlines()


if __name__ == "__main__":
    args = parse_args()

    if not args.efix_file:
        sys.exit(1)

    if args.operation == "apars":
        apars = efix_apars(args.efix_file)
        if apars:
            print(*apars, sep="\n")

    elif args.operation == "description":
        descr = efix_description(args.efix_file)
        print(descr)

    elif args.operation == "files":
        files = efix_files(args.efix_file)

        if "ALL" in args.filter_keys:
            _fk = None
        else:
            _fk = args.filter_keys

        for (f, meta) in files.items():
            sys.stdout.write(f)
            if _fk is None or _fk:
                for k in (_fk if _fk else meta.keys()):
                    if k in meta:
                        if args.raw_output:
                            sys.stdout.write(" %s" % (meta[k]))
                        else:
                            sys.stdout.write(" %s=%s" % (k, meta[k]))
            sys.stdout.write("\n")

    elif args.operation == "info":
        info_dict = efix_metadata(args.efix_file)
        filtered_info  = {k: v for (k, v) in info_dict.items() if not args.filter_keys or k in args.filter_keys}
        if args.raw_output:
            print(*(v for (k, v) in filtered_info.items()), sep="\n")
        else:
            print(*("%s=%s" % (k, v) for (k, v) in filtered_info.items()), sep="\n")

    elif args.operation == "lku_capable":
        info_dict = efix_metadata(args.efix_file)
        lku_capable = info_dict.get("LKU_CAPABLE", "no")
        print(lku_capable)
        sys.exit(1 * (not efix_strtobool(lku_capable)))

    elif args.operation == "prereqs":
        prereqs = efix_prereqs(args.efix_file)
        if prereqs:
            print(*prereqs, sep="\n")

    elif args.operation == "requires_reboot":
        info_dict = efix_metadata(args.efix_file)
        reboot = info_dict.get("REBOOT", "unknown")
        print(reboot)
        sys.exit(1 * (not efix_strtobool(reboot)))
