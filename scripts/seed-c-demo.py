"""Populate a local, initialized Evently C SQLite database with a single demo fixture."""

import argparse
import hashlib
import json
import secrets
import sqlite3
from contextlib import closing
from datetime import datetime, timedelta, timezone
from pathlib import Path
from uuid import uuid4


DEMO_PASSWORD = "EventlyDemo2026!"
DEMO_DOMAIN = "demo.evently.test"
VIETNAM = timezone(timedelta(hours=7))

PEOPLE = {
    "linh": ("Thảo Linh", "Thích tổ chức những buổi gặp nhỏ, trao đổi sách và đi dạo quanh Hà Nội."),
    "an": ("Minh An", "Tìm bạn đi cà phê và nghe nhạc acoustic."),
    "mai": ("Ngọc Mai", "Cuối tuần thường vẽ và làm gốm."),
    "khoa": ("Đăng Khoa", "Thích thiết kế, chạy bộ và chụp ảnh."),
    "minh": ("Nhật Minh", "Hay ghé các buổi đọc sách và sinh hoạt cộng đồng."),
    "vy": ("Khánh Vy", "Muốn tìm thêm bạn để chơi nhạc."),
    "tung": ("Sơn Tùng", "Thích đi bộ và chụp ảnh phố."),
    "ha": ("Thanh Hà", "Thích cây xanh, picnic và các buổi gặp ngoài trời."),
    "nam": ("Hoàng Nam", "Cuối tuần đi nghe nhạc hoặc đổi sách."),
    "tram": ("Bảo Trâm", "Khám phá sự kiện công khai với một tài khoản chưa có quan hệ."),
}

# key, owner, title, day offset, hour in Vietnam, category, area, location, cover asset.
# A key prefixed with private_ creates a private event.
EVENTS = (
    ("coffee", "an", "Cà phê chiều ở Tây Hồ", 0, 23, "social", "Tây Hồ", "Hiên Cà Phê", "coffee"),
    ("brunch", "linh", "Brunch bên hồ", 1, 10, "social", "Tây Hồ", "Bếp ven hồ", "brunch"),
    ("picnic", "linh", "Picnic và đọc thơ", 2, 16, "outdoors", "Long Biên", "Bãi cỏ ven sông", "picnic"),
    ("books", "linh", "Hẹn đổi sách ở Cầu Giấy", 3, 9, "books", "Cầu Giấy", "Góc đọc sách", "books"),
    ("ceramics", "linh", "Thử làm gốm buổi sáng", 6, 10, "creative", "Long Biên", "Xưởng Gốm Mộc", "ceramics"),
    ("private_dinner", "linh", "Bữa tối riêng của Linh", 4, 19, "social", "Hoàn Kiếm", "Bếp Nhỏ", "dinner"),
    ("private_film", "an", "Đêm phim riêng của An", 2, 19, "creative", "Đống Đa", "Phòng phim An", "film"),
    ("private_hidden", "an", "Bữa tối chỉ nhóm của An", 5, 19, "social", "Ba Đình", "Bếp Đèn Vàng", "dinner"),
    ("private_garden", "mai", "Vườn nhỏ của Mai", 4, 8, "outdoors", "Long Biên", "Vườn cộng đồng", "garden"),
    ("private_declined", "khoa", "Xưởng vẽ riêng của Khoa", 7, 14, "creative", "Tây Hồ", "Xưởng Vẽ", "painting"),
    ("acoustic", "khoa", "Acoustic dưới dây đèn", 3, 19, "music", "Đống Đa", "Sân Gạch", "acoustic"),
    ("walk", "minh", "Dạo hồ sáng sớm", "weekend", 7, "outdoors", "Tây Hồ", "Đường ven hồ", "walk"),
    ("design", "an", "Design & Coffee", 10, 14, "work", "Ba Đình", "Studio 27", "design"),
    ("cowork", "tung", "Một ngày làm việc cùng nhau", 18, 9, "work", "Cầu Giấy", "Không gian làm việc", "cowork"),
    ("other", "vy", "Gặp nhau bàn chuyện đồ thủ công", 8, 15, "other", "Hoàn Kiếm", "Nhà sinh hoạt chung", None),
    ("photos", "linh", "Ảnh phố cuối thu", -2, 15, "creative", "Hoàn Kiếm", "Phố đi bộ", "photos"),
    ("past_acoustic", "nam", "Đêm nhạc tháng trước", -14, 19, "music", "Đống Đa", "Sân Gạch", "acoustic"),
    ("past_books", "ha", "Phiên đổi sách cũ", -45, 9, "books", "Cầu Giấy", "Góc đọc sách", "books"),
)


def demo_email(key):
    return f"{key}@{DEMO_DOMAIN}"


def iso(value):
    return value.astimezone(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")


def event_time(day, hour, now):
    if day == "weekend":
        day = (5 - now.weekday()) % 7
        if now.weekday() >= 5:
            # Use the part of the current weekend that has not yet passed when possible.
            day = 6 - now.weekday()
            if day == 0:
                hour = 23
    start = (now + timedelta(days=day)).replace(hour=hour, minute=30, second=0, microsecond=0)
    if day == 0 and start <= now:
        # Keep today's fixture upcoming even when seeding late in the evening.
        start = min(now + timedelta(minutes=10), now.replace(hour=23, minute=59, second=59, microsecond=999000))
        if start <= now:
            start = now + timedelta(minutes=1)
    return iso(start)


def add_attendee(db, event_id, user_id):
    db.execute("INSERT OR IGNORE INTO event_attendees(event_id,user_id) VALUES(?,?)", (event_id, user_id))


def seed(db, now):
    db.execute("BEGIN IMMEDIATE")
    if db.execute("SELECT 1 FROM users WHERE email=?", (demo_email("linh"),)).fetchone():
        return False

    def when(days_ago=0):
        return iso(now - timedelta(days=days_ago, minutes=12))

    users = {}
    events = {}
    owners = {}

    def log(actor, action, detail=None, days_ago=0):
        db.execute(
            "INSERT INTO activity_logs(id,actor,action,detail,at) VALUES(?,?,?,?,?)",
            (str(uuid4()), users[actor], action, json.dumps(detail or {}), when(days_ago)),
        )

    for key, (name, bio) in PEOPLE.items():
        user_id = users[key] = str(uuid4())
        salt = secrets.token_hex(16)
        digest = hashlib.scrypt(DEMO_PASSWORD.encode(), salt=salt.encode(), n=16384, r=8, p=1, dklen=64)
        db.execute(
            "INSERT INTO users(id,name,email,bio,salt,password_hash,created_at) VALUES(?,?,?,?,?,?,?)",
            (user_id, name, demo_email(key), bio, salt, digest.hex(), when(55)),
        )
        log(key, "account.register", days_ago=55)

    for key, owner, title, day, hour, category, area, location, cover in EVENTS:
        event_id = events[key] = str(uuid4())
        owners[key] = owner
        visibility = "private" if key.startswith("private_") else "public"
        created = max(4, (-day + 3) if isinstance(day, int) else 4)
        db.execute(
            "INSERT INTO events(id,owner,title,description,location,starts_at,visibility,"
            "category,area,cover,created_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)",
            (event_id, users[owner], title, f"Sự kiện thử nghiệm ở {area}.",
             f"{location} · {area}, Hà Nội", event_time(day, hour, now), visibility, category, area,
             f"/assets/events/{cover}.svg" if cover else None, when(created)),
        )
        add_attendee(db, event_id, users[owner])
        log(owner, "event.create", {"eventId": event_id}, created)

    for first, second in (("linh", "an"), ("linh", "mai"), ("linh", "khoa"), ("linh", "minh"), ("an", "khoa")):
        low, high = sorted((users[first], users[second]))
        db.execute("INSERT INTO friendships(first_id,second_id,at) VALUES(?,?,?)", (low, high, when(6)))
        log(first, "friend.accept", {"from": users[second]}, 6)

    for sender, recipient in (("vy", "linh"), ("ha", "linh"), ("linh", "tung")):
        db.execute("INSERT INTO friend_requests(id,from_id,to_id,at) VALUES(?,?,?,?)",
                   (str(uuid4()), users[sender], users[recipient], when(2)))
        log(sender, "friend.request", {"to": users[recipient]}, 2)

    for event, recipient, status in (
        ("private_film", "linh", "pending"), ("acoustic", "linh", "pending"),
        ("private_garden", "linh", "accepted"), ("private_declined", "linh", "declined"),
        ("private_dinner", "mai", "pending"), ("brunch", "minh", "pending"),
        ("private_hidden", "khoa", "accepted"),
    ):
        invite_id = str(uuid4())
        owner = owners[event]
        db.execute(
            "INSERT INTO invitations(id,event_id,from_id,user_id,status,at) VALUES(?,?,?,?,?,?)",
            (invite_id, events[event], users[owner], users[recipient], status, when(2)),
        )
        log(owner, "event.invite", {"eventId": events[event], "userId": users[recipient]}, 2)
        if status != "pending":
            log(recipient, "event.invitation.respond", {"invitationId": invite_id, "status": status}, 1)
        if status == "accepted":
            add_attendee(db, events[event], users[recipient])

    for event, requester, status in (
        ("brunch", "ha", "pending"), ("picnic", "nam", "pending"), ("books", "vy", "pending"),
        ("brunch", "an", "accepted"), ("picnic", "tung", "declined"),
        ("design", "linh", "pending"), ("walk", "linh", "accepted"), ("cowork", "linh", "declined"),
    ):
        request_id = str(uuid4())
        db.execute("INSERT INTO join_requests(id,event_id,user_id,status,at) VALUES(?,?,?,?,?)",
                   (request_id, events[event], users[requester], status, when(1)))
        log(requester, "event.join.request", {"eventId": events[event]}, 1)
        if status != "pending":
            log(owners[event], "event.join.respond", {"requestId": request_id, "status": status})
        if status == "accepted":
            add_attendee(db, events[event], users[requester])

    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--db", required=True, type=Path, help="SQLite file already initialized by Evently C")
    args = parser.parse_args()
    if not args.db.is_file():
        parser.error("SQLite file not found. Start Evently C with this file before seeding.")
    with closing(sqlite3.connect(f"{args.db.resolve().as_uri()}?mode=rw", uri=True, timeout=5)) as db:
        db.execute("PRAGMA foreign_keys=ON")
        with db:
            added = seed(db, datetime.now(VIETNAM))
    if added:
        print(f"Đã thêm {len(PEOPLE)} tài khoản và {len(EVENTS)} sự kiện demo.")
    else:
        print("Bộ dữ liệu demo đã có trong file này.")
    print(f"Tài khoản chính: {demo_email('linh')}. Mật khẩu chung của fixture: {DEMO_PASSWORD}")


if __name__ == "__main__":
    main()
