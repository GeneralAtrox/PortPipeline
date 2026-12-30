"""One rented Linux analysis server on AWS spot, from nothing to gone: cost, launch, state, end. spot_job.py does the work on it.

  py -3.12 tools/AutoOnboard/spot_server.py plan   --type c7a.32xlarge --price 1.11
  py -3.12 tools/AutoOnboard/spot_server.py launch --job J --dir D --profile P --region R --type T --price 1.11 [--hours 4] --ssh-key K
  py -3.12 tools/AutoOnboard/spot_server.py look   --dir D        py -3.12 tools/AutoOnboard/spot_server.py end --dir D

Dry run unless --pressed (the user's go-ahead for this very job, as onboard_bring.py --pressed): every aws command goes through aws(),
which without it prints the command, answers as AWS would and reaches nothing. The record (D/server.json) holds ids, address, price and times:
no key, no account number. --account-end (launch --pressed needs it) is the last digits of the account meant, compared, never written.

Limits, each on its own: (1) a one-time spot request with a price cap (--max-price); (2) the end time, worked out from LIMIT_USD at that cap with
disk, address and a reserve for traffic, handed to the server itself (spot_first.sh: its own timer and its own scheduled shutdown), so it
ends with this laptop off; (3) shutting down terminates, and the encrypted disk is deleted with it; (4) idle stop there; (5) all servers in
the account, another project's too, stay at or below ACCOUNT_THREADS. Everything made carries the tag TAG; look and end read the
resources again by that tag and refuse anything without it. ssh is open to this address only.
The image is Canonical's Ubuntu 24.04; its id is looked up once and kept in the record (--image repeats it exactly).

Nearest existing: tools/GameMonitor/app/gm_cloud.py - it starts and stops one server that exists, by the user's press, with the disk kept;
it never makes, tags, limits or deletes one. machine_setup.py sets up a machine that is already reachable.
"""
import argparse
import datetime
import json
import os
import pathlib
import shutil
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
TAG = "phangrade-analysis"
LIMIT_USD = 15.0  # the user, 2026-12-27: per job, before tax
ACCOUNT_THREADS = 256  # the account's other project has a server of its own there: both together stay at or below this
RESERVE_USD = 1.0  # traffic home, the minutes AWS takes to end it
DISK_GB_MONTH, IPV4_HOUR, OUT_GB = 0.0928, 0.005, 0.09  # London, gp3 with its free 3,000 IOPS and 125 MB/s
SIZES = {"m7i.8xlarge": (32, 128), "m7a.8xlarge": (32, 128), "c7a.24xlarge": (96, 192), "c7a.32xlarge": (128, 256)}  # threads, GB; m7a and c7a: a thread is a whole core
DISK_GB = 200
UBUNTU = "/aws/service/canonical/ubuntu/server/24.04/stable/current/amd64/hvm/ebs-gp3/ami-id"
SPOT_QUOTA = "L-34B43A08"  # EC2 "All Standard (A, C, D, H, I, M, R, T, Z) Spot Instance Requests", counted in threads
OWN_IP = "https://checkip.amazonaws.com"
CHANGES = ("run-instances", "create-security-group", "authorize-security-group-ingress", "terminate-instances", "delete-security-group")
LIVE = "pending,running,stopping,stopped,shutting-down"


class Aws:
    """The one place an aws command runs. pressed False: printed, answered from CANNED, nothing sent."""

    def __init__(self, profile, region, pressed):
        self.head, self.pressed, self.made = ["aws", "--profile", profile, "--region", region, "--output", "json", "--no-cli-pager"], pressed, {}

    def __call__(self, service, verb, *args, wait=60):
        argv = [*self.head, service, verb, *map(str, args)]
        kind = "CHANGE" if verb in CHANGES else "read"
        assert kind == "CHANGE" or verb.split("-")[0] in ("describe", "get"), f"not a command this tool may send: {verb}"
        if not self.pressed:
            print(f"DRY RUN {kind}: {subprocess.list2cmdline(argv)}")
            return self.canned(verb, args)
        exe = shutil.which("aws") or sys.exit("the aws command line is not installed here")
        r = subprocess.run([exe, *argv[1:]], capture_output=True, text=True, timeout=wait, stdin=subprocess.DEVNULL)
        if r.returncode:
            raise RuntimeError(f"aws {service} {verb}: {(r.stderr or r.stdout).strip()[-400:]}")
        return json.loads(r.stdout or "{}")

    def canned(self, verb, args):
        """What AWS answers to a launch that goes well; the dry run's server has existed once run-instances was "sent"."""
        tag = [{"Key": TAG, "Value": "dry-run"}]
        inst = {"InstanceId": "i-dryrun", "State": {"Name": "running"}, "PublicIpAddress": "203.0.113.10", "Tags": tag, "InstanceType": "dry", "CpuOptions": {"CoreCount": 64, "ThreadsPerCore": 1},
                "Placement": {"AvailabilityZone": "dry-a"}, "SecurityGroups": [{"GroupId": "sg-dryrun"}]}
        self.made[verb] = True
        there = "run-instances" in self.made and "terminate-instances" not in self.made or "look" in self.made
        return {"get-caller-identity": {"Account": "dry"}, "get-parameter": {"Parameter": {"Value": "ami-dryrun"}},
                "get-service-quota": {"Quota": {"Value": 256.0}}, "describe-vpcs": {"Vpcs": [{"VpcId": "vpc-dryrun"}]},
                "describe-spot-price-history": {"SpotPriceHistory": []}, "create-security-group": {"GroupId": "sg-dryrun"},
                "describe-security-groups": {"SecurityGroups": [{"GroupId": "sg-dryrun", "Tags": tag}]},
                "run-instances": {"Instances": [inst]},
                "describe-instances": {"Reservations": [{"Instances": [inst]}] if there else []}}.get(verb, {})


def hourly(price, disk=DISK_GB):
    return price + disk * DISK_GB_MONTH / 730 + IPV4_HOUR


def limits(price, max_price, hours, disk):
    """(hours it may run, the most it can cost, what it costs at today's price): the hours asked, never past LIMIT_USD at the price cap."""
    most = (LIMIT_USD - RESERVE_USD) / hourly(max_price, disk)
    h = min(hours or most, most)
    return h, h * hourly(max_price, disk) + RESERVE_USD, h * hourly(price, disk)


def say_cost(a, when="start"):
    h, worst, now = limits(a.price, a.max_price, a.hours, a.disk)
    t, gb = SIZES[a.type]
    print(f"COST at {when}: {a.type} ({t} threads, {gb} GB) at ${a.price:.2f} an hour, cap ${a.max_price:.2f}; with {a.disk} GB disk and address "
          f"${hourly(a.price, a.disk):.3f} an hour. Ends itself after {h:.1f} h: ${now:.2f} at today's price, never over ${worst:.2f} "
          f"(limit ${LIMIT_USD:.0f}, before tax). Traffic home: the first 100 GB a month are free, then ${OUT_GB} a GB.")
    return h


def flat(answer):
    return [i for r in answer.get("Reservations", []) for i in r["Instances"]]


def ours(aws):
    return flat(aws("ec2", "describe-instances", "--filters", f"Name=tag-key,Values={TAG}", f"Name=instance-state-name,Values={LIVE}"))


def others(aws, new):
    """Stops unless the threads of every server in the account, a stopped one too (its owner may start it), and new ones fit
    ACCOUNT_THREADS. Reads only: nothing without TAG is ever changed."""
    used = 0
    for i in flat(aws("ec2", "describe-instances", "--filters", f"Name=instance-state-name,Values={LIVE}")):
        c = i.get("CpuOptions") or sys.exit(f"{i['InstanceId']}: AWS did not say how many threads it has: nothing started")
        n = c["CoreCount"] * c["ThreadsPerCore"]
        used += n
        print(f"in the account: {i['InstanceId']} {i['InstanceType']}, {n} threads, {i['State']['Name']}{'' if tagged(i) else ', not ours: left alone'}")
    if used + new > ACCOUNT_THREADS:
        sys.exit(f"{used} threads in the account and {new} new ones are over {ACCOUNT_THREADS}: nothing started; a smaller --type may fit")
    print(f"threads: {used} in the account + {new} new, at most {ACCOUNT_THREADS}")


def tagged(x):
    return any(t.get("Key") == TAG for t in x.get("Tags") or [])


def launch(a):
    d = pathlib.Path(a.dir)
    rec = d / "server.json"
    if rec.is_file() and json.loads(rec.read_text(encoding="utf-8")).get("state") not in (None, "gone", "dry run"):
        sys.exit(f"{rec} names a server that has not been ended: look or end first")
    key = pathlib.Path(a.ssh_key)
    pub = pathlib.Path(str(key) + ".pub").read_text(encoding="ascii").strip()
    assert "'" not in pub and "\n" not in pub and pub.startswith("ssh-"), "not one public key line"
    hours = say_cost(a)
    aws = Aws(a.profile, a.region, a.pressed)
    if a.pressed:
        assert a.account_end and a.account_end.isdigit() and len(a.account_end) >= 4, "--pressed needs --account-end (the last 4 digits of the account meant)"
        if not aws("sts", "get-caller-identity")["Account"].endswith(a.account_end):
            sys.exit(f"profile {a.profile} is signed in to another account: nothing started")
    else:
        aws("sts", "get-caller-identity")
    if a.pressed and (have := ours(aws)):
        sys.exit(f"an analysis server exists already ({', '.join(i['InstanceId'] for i in have)}): one at a time")
    quota = aws("service-quotas", "get-service-quota", "--service-code", "ec2", "--quota-code", SPOT_QUOTA)["Quota"]["Value"]
    if quota < SIZES[a.type][0]:
        sys.exit(f"this account may hold {quota:.0f} spot threads, {a.type} needs {SIZES[a.type][0]}: use a smaller --type")
    others(aws, SIZES[a.type][0])
    start = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    zones = {}
    for s in aws("ec2", "describe-spot-price-history", "--instance-types", a.type, "--product-descriptions", "Linux/UNIX", "--start-time", start)["SpotPriceHistory"]:
        zones[s["AvailabilityZone"]] = float(s["SpotPrice"])
    zone = a.zone or (min(zones, key=zones.get) if zones else "")
    if zones:
        print("spot price now: " + ", ".join(f"{z} ${p:.3f}" for z, p in sorted(zones.items())))
        if zones.get(zone, 9e9) > a.max_price:
            sys.exit(f"{zone} is over the cap of ${a.max_price}: nothing started")
        a.price = zones[zone]
    image = a.image or aws("ssm", "get-parameter", "--name", UBUNTU)["Parameter"]["Value"]
    vpc = aws("ec2", "describe-vpcs", "--filters", "Name=is-default,Values=true")["Vpcs"][0]["VpcId"]
    ip = subprocess.run(["curl", "-fsS", "-m", "15", OWN_IP], capture_output=True, text=True, timeout=30).stdout.strip() if a.pressed else "203.0.113.7"
    assert ip.count(".") == 3 and all(p.isdigit() and int(p) < 256 for p in ip.split(".")), f"no address of ours: {ip!r}"
    tags = lambda *kinds: [f"ResourceType={k},Tags=[{{Key={TAG},Value={a.job}}},{{Key=Name,Value={TAG}-{a.job}}}]" for k in kinds]  # noqa: E731
    d.mkdir(parents=True, exist_ok=True)
    now = int(time.time())
    out = {"job": a.job, "state": "starting", "profile": a.profile, "region": a.region, "type": a.type, "price": a.price, "max_price": a.max_price,
           "disk": a.disk, "image": image, "launched": now, "end": now + int(hours * 3600), "key": str(key), "known_hosts": str(d / "known_hosts")}
    save = lambda: rec.write_text(json.dumps(out, indent=1), encoding="utf-8") if a.pressed else None  # noqa: E731
    out["group"] = aws("ec2", "create-security-group", "--group-name", f"{TAG}-{a.job}-{now}", "--description", f"{TAG} ssh from one address",
                       "--vpc-id", vpc, "--tag-specifications", *tags("security-group"))["GroupId"]
    save()  # each id is on disk as soon as AWS gave it, so a launch cut short can still be ended
    first = (HERE / "spot_first.sh").read_text(encoding="ascii").replace("\r\n", "\n")
    for k, v in (("END", out["end"]), ("IDLE", a.idle), ("HOLD", a.hold), ("SSHKEY", pub)):
        assert first.count(f"@{k}@") == 1
        first = first.replace(f"@{k}@", str(v))
    ud = d / "first-boot.sh"
    ud.write_bytes(first.encode("ascii"))
    try:
        aws("ec2", "authorize-security-group-ingress", "--group-id", out["group"], "--protocol", "tcp", "--port", 22, "--cidr", f"{ip}/32")
        disk = {"DeviceName": "/dev/sda1", "Ebs": {"VolumeSize": a.disk, "VolumeType": "gp3", "Encrypted": True, "DeleteOnTermination": True}}
        spot = {"MarketType": "spot", "SpotOptions": {"MaxPrice": f"{a.max_price}", "SpotInstanceType": "one-time", "InstanceInterruptionBehavior": "terminate"}}
        got = aws("ec2", "run-instances", "--image-id", image, "--instance-type", a.type, "--count", 1, "--client-token", f"{TAG}-{a.job}-{now}",
                  "--instance-market-options", json.dumps(spot), "--instance-initiated-shutdown-behavior", "terminate",
                  "--block-device-mappings", json.dumps([disk]), "--metadata-options", "HttpTokens=required,HttpEndpoint=enabled,HttpPutResponseHopLimit=1",
                  "--security-group-ids", out["group"], *(["--placement", f"AvailabilityZone={zone}"] if zone else []),
                  "--user-data", f"file://{ud.as_posix()}", "--tag-specifications", *tags("instance", "volume", "network-interface", "spot-instances-request"), wait=120)
    except (RuntimeError, subprocess.TimeoutExpired) as e:
        print(f"the launch failed: {e}")
        out["state"] = "launch failed"
        save()
        end(argparse.Namespace(**{**vars(a), "rec": out}))
        return 2  # no server: never 0, whatever end found
    out.update(instance=got["Instances"][0]["InstanceId"], zone=zone, state="started")
    save()
    for _ in range(30):
        i = flat(aws("ec2", "describe-instances", "--instance-ids", out["instance"]))[0]
        out.update(ip=i.get("PublicIpAddress"), state=i["State"]["Name"])
        if out["ip"] and out["state"] == "running" or out["state"] in ("terminated", "shutting-down"):
            break
        time.sleep(10)
    save()
    ends = time.strftime("%H:%M", time.localtime(out["end"]))
    print(f"{'server' if a.pressed else 'DRY RUN: server'} {out['instance']} {out['state']} at {out['ip']}; it ends itself at {ends}. Next: spot_job.py setup --dir {a.dir}")
    if not a.pressed:
        end(argparse.Namespace(**{**vars(a), "rec": out}))  # the other half, printed too
        ud.unlink()
    return 0


def record(a):
    f = pathlib.Path(a.dir) / "server.json"
    return json.loads(f.read_text(encoding="utf-8")) if f.is_file() else sys.exit(f"no server record in {a.dir}")


def spent(rec, until=None):
    h = max(0.0, (until or time.time()) - rec["launched"]) / 3600
    return h, h * hourly(rec["price"], rec["disk"])


def look(a):
    rec = record(a)
    here = ours(Aws(rec["profile"], rec["region"], a.pressed))
    h, usd = spent(rec)
    print(f"recorded: {rec.get('instance')} {rec['state']}, {h:.2f} h, about ${usd:.2f}; ends itself {time.strftime('%H:%M', time.localtime(rec['end']))}")
    print("AWS says: " + (", ".join(f"{i['InstanceId']} {i['State']['Name']}" for i in here) or "no analysis server exists"))
    return 0


def end(a):
    """Terminates the recorded server and deletes its ssh rule set, each only after AWS says it carries TAG; then looks until both are gone."""
    rec = getattr(a, "rec", None) or record(a)
    aws = Aws(rec["profile"], rec["region"], a.pressed)
    aws.made.update({"look": True} if not a.pressed else {})
    if not rec.get("instance") and rec["state"] != "gone":  # a launch cut short before the id was written: found by its own tag and job
        rec["instance"] = next((i["InstanceId"] for i in ours(aws) if any(t["Key"] == TAG and t["Value"] == rec["job"] for t in i["Tags"])), None)
    if rec.get("instance"):
        for i in flat(aws("ec2", "describe-instances", "--instance-ids", rec["instance"])):
            assert tagged(i), f"{i['InstanceId']} does not carry the tag {TAG}: not touched"
            if i["State"]["Name"] != "terminated":
                aws("ec2", "terminate-instances", "--instance-ids", i["InstanceId"])
        for _ in range(40 if a.pressed else 0):
            if all(i["State"]["Name"] == "terminated" for i in flat(aws("ec2", "describe-instances", "--instance-ids", rec["instance"]))):
                break
            time.sleep(10)
        else:
            if a.pressed:
                sys.exit(f"{rec['instance']} is not gone after 400 s: run end again")
    if rec.get("group"):
        for g in aws("ec2", "describe-security-groups", "--filters", f"Name=group-id,Values={rec['group']}").get("SecurityGroups", []):
            assert tagged(g), f"{g['GroupId']} does not carry the tag {TAG}: not touched"
            aws("ec2", "delete-security-group", "--group-id", g["GroupId"])
    h, usd = spent(rec)
    print(f"COST at end: {h:.2f} h at ${rec['price']:.2f} an hour with disk and address: about ${usd:.2f} (limit ${LIMIT_USD:.0f}); the bill has the exact figure")
    if a.pressed:
        rec.update(state="gone", ended=int(time.time()), cost=round(usd, 2))
        (pathlib.Path(a.dir) / "server.json").write_text(json.dumps(rec, indent=1), encoding="utf-8")
        left = ours(aws)
        print("AWS says: " + (", ".join(i["InstanceId"] for i in left) + " STILL THERE" if left else "no analysis server is left"))
        return 1 if left else 0
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("cmd", choices=("plan", "launch", "look", "end"))
    ap.add_argument("--dir", default="")
    ap.add_argument("--job", default="")
    ap.add_argument("--profile", default="")
    ap.add_argument("--region", default="")
    ap.add_argument("--type", choices=sorted(SIZES), default="c7a.32xlarge")
    ap.add_argument("--price", type=float, default=0.0)
    ap.add_argument("--max-price", type=float, default=0.0)  # default: 1.3 times --price
    ap.add_argument("--hours", type=float, default=0.0)  # default: as long as LIMIT_USD allows
    ap.add_argument("--disk", type=int, default=DISK_GB)
    ap.add_argument("--idle", type=int, default=20)
    ap.add_argument("--hold", type=int, default=90)
    ap.add_argument("--zone", default="")
    ap.add_argument("--image", default="")
    ap.add_argument("--ssh-key", default="")
    ap.add_argument("--account-end", default="")
    ap.add_argument("--pressed", action="store_true", help="the user's go-ahead for this job: without it nothing reaches AWS")
    a = ap.parse_args(argv)
    if a.cmd in ("plan", "launch"):
        assert a.price > 0, "--price: the spot price an hour"
        a.max_price = a.max_price or round(a.price * 1.3, 2)
        if a.cmd == "plan":
            say_cost(a, "plan")
            return 0
        assert a.job.replace("-", "").isalnum() and a.dir and a.profile and a.region and a.ssh_key, "launch needs --job (letters, digits, -) --dir --profile --region --ssh-key"
    else:
        assert a.dir, "--dir: the job's folder"
    return {"launch": launch, "look": look, "end": end}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
