"""Kiểm tra quan hệ bạn bè, danh sách và thông báo qua các kết nối TCP độc lập."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import sys
import unittest

from test_accounts import AN, BINH, PASSWORD, ServerCase


SEND = "SEND_FRIEND_REQUEST"
RESPOND = "RESPOND_FRIEND_REQUEST"
REQUESTS = "GET_FRIEND_REQUESTS"
FRIENDS = "GET_FRIENDS"
EMPTY = "200|OK|total=0|page=1|page_size=20|count=0"
PENDING = "201|CREATED|request_id=1|status=PENDING"


class Friends(ServerCase):
    server = Path(sys.argv.pop(1)).resolve() if __name__ == "__main__" else None

    def pair(self):
        self.register()
        self.register("Binh")
        self.assertIn("user_id=1", self.an.request(AN))
        self.binh = self.connect()
        self.assertIn("user_id=2", self.binh.request(BINH))

    def test_validation_and_permissions(self):
        for cmd in [SEND, RESPOND, "UNFRIEND", FRIENDS, REQUESTS]:
            self.assertEqual(self.an.request(cmd + "|x=sai"), "401|AUTHENTICATION_REQUIRED")
        self.pair()
        for cmd, key in [
            (SEND, "user_id"), (SEND + "|username=abc|user_id=1", "username"),
            (SEND + "|user_id=1|message=x\\ny", "message"),
            (SEND + "|username=Binh|message=" + "ế" * 201, "message"),
            ("UNFRIEND|user_id=0", "user_id"), ("UNFRIEND|username=an", "username"),
            (RESPOND + "|request_id=-1|action=ACCEPT", "request_id"),
            (RESPOND + "|request_id=1|action=accept", "action"),
            (FRIENDS + "|keyword=   ", "keyword"), (FRIENDS + "|keyword=" + "ế" * 51, "keyword"),
            (FRIENDS + "|filter_status=OFFLINE", "filter_status"), (FRIENDS + "|page=0", "page"),
            (FRIENDS + "|page_size=51", "page_size"), (REQUESTS + "|direction=ALL", "direction"),
            (REQUESTS + "|page=9223372036854775808", "page"),
        ]:
            self.assertEqual(self.an.request(cmd), "400|INVALID_FIELD|field=" + key, cmd)
        for cmd in (SEND, "UNFRIEND"):
            self.assertEqual(self.an.request(cmd + "|username= AN_01 "), "400|CANNOT_TARGET_SELF")
            self.assertEqual(self.an.request(cmd + "|user_id=1"), "400|CANNOT_TARGET_SELF")
            self.assertEqual(self.an.request(cmd + "|user_id=99"), "404|USER_NOT_FOUND")
        self.assertEqual(self.an.request(SEND + "|user_id=2"), PENDING)
        self.assertIn("101|PUSH_FRIEND_REQ|request_id=1", self.binh.read())
        self.assertEqual(self.an.request(SEND + "|username=binh"), "409|FRIEND_REQUEST_PENDING")
        self.assertEqual(self.an.request("UNFRIEND|username=Binh"), "404|FRIENDSHIP_NOT_FOUND")
        accept = RESPOND + "|request_id=1|action=ACCEPT"
        self.assertEqual(self.an.request(accept), "403|NOT_REQUEST_ADDRESSEE")
        self.assertEqual(self.binh.request(RESPOND + "|request_id=1|action=REJECT"), "200|OK")
        self.assertEqual(self.binh.request(accept), "404|FRIEND_REQUEST_NOT_FOUND")
        self.assertEqual(self.an.request(REQUESTS + "|direction=OUTGOING"), EMPTY)
        self.assertEqual(self.an.request(SEND + "|user_id=2"), "201|CREATED|request_id=2|status=PENDING")
        self.assertIn("101|PUSH_FRIEND_REQ|request_id=2", self.binh.read())

    def test_offline_requests_acceptance_and_presence(self):
        self.register()
        self.register("Binh")
        self.assertIn("user_id=1", self.an.request(AN))
        message = r"Chào \| Bình \\ nhé"
        self.assertEqual(self.an.request(SEND + "|username= bINH |message= " + message + " "), PENDING)
        created = self.db.execute("SELECT created_at FROM friendships").fetchone()[0]
        self.assertEqual(self.an.request(REQUESTS + "|direction=OUTGOING"),
                         "200|OK|total=1|page=1|page_size=20|count=1")
        self.assertEqual(self.an.read(), "ITEM|request_id=1|user_id=2|username=Binh|full_name=Nguyễn An"
                         f"|message={message}|created_at={created}")
        self.assertEqual(self.an.request(FRIENDS), EMPTY)
        self.assertEqual(self.an.request("LOGOUT"), "200|OK")
        last_seen = self.db.execute("SELECT last_seen FROM users WHERE user_id=1").fetchone()[0]
        b = self.connect()
        self.assertIn("pending_friend_requests=1", b.request(BINH))
        b.send(REQUESTS, "PING")
        self.assertEqual(b.read(), "200|OK|total=1|page=1|page_size=20|count=1")
        self.assertEqual(b.read(), "ITEM|request_id=1|user_id=1|username=An_01|full_name=Nguyễn An"
                         f"|message={message}|created_at={created}")
        self.assertEqual(b.read(), "200|PONG")
        accept = RESPOND + "|request_id=1|action=ACCEPT"
        self.assertEqual(b.request(accept), "200|OK|request_id=1|user_id=1|username=An_01"
                         f"|full_name=Nguyễn An|online_status=OFFLINE|last_seen={last_seen}")
        self.assertEqual(b.request(accept), "409|REQUEST_ALREADY_PROCESSED")
        self.assertEqual(b.request(SEND + "|user_id=1"), "409|ALREADY_FRIENDS")
        self.assertEqual(b.request(REQUESTS), EMPTY)
        self.assertEqual(b.request(FRIENDS + "|filter_status=ONLINE_ONLY"), EMPTY)
        self.assertIn("user_id=1", self.an.request(AN))
        self.assertEqual(b.read(), "103|PUSH_FRIEND_STATUS|user_id=1|username=An_01|status=ONLINE|last_seen=0")
        self.assertEqual(self.an.request(accept), "403|NOT_REQUEST_ADDRESSEE")
        self.assertIn("relation=FRIEND", self.an.request("GET_PROFILE|user_id=2"))
        self.assertEqual(b.request("UNFRIEND|username=an_01"), "200|OK|revoked_invitations=0")
        self.assertEqual(self.an.read(), "104|PUSH_FRIEND_REMOVED|user_id=2|username=Binh|full_name=Nguyễn An")
        self.assertTrue(self.an.request("GET_PROFILE|user_id=2").endswith("|relation=NONE"))
        self.assertEqual(b.request("LOGOUT"), "200|OK")
        self.assertEqual(self.an.request(FRIENDS), EMPTY)

    def test_crossing_requests(self):
        self.pair()
        # Cả hai client đều nhận đúng một phản hồi và một thông báo, theo thứ tự bất kỳ.
        def send(client, target):
            client.send(f"{SEND}|user_id={target}")
            return [client.read(), client.read()]
        with ThreadPoolExecutor(max_workers=2) as pool:
            a = pool.submit(send, self.an, 2)
            b = pool.submit(send, self.binh, 1)
            left, right = a.result(), b.result()
        self.assertCountEqual([line for line in left + right if line[0] == "2"],
                              [PENDING, "200|OK|request_id=1|status=ACCEPTED"])
        first, second = (left, right) if PENDING in left else (right, left)
        self.assertTrue(any(line.startswith("102|PUSH_FRIEND_ACC|request_id=1|") for line in first))
        self.assertTrue(any(line.startswith("101|PUSH_FRIEND_REQ|request_id=1|") for line in second))
        self.assertEqual(self.db.execute("SELECT request_id,status FROM friendships").fetchall(),
                         [(1, "ACCEPTED")])
        self.assertEqual(self.an.request(REQUESTS), EMPTY)
        self.assertEqual(self.binh.request(REQUESTS), EMPTY)

    def test_unfriend_revokes_only_invitations_after_commit(self):
        self.register()
        self.register("Binh")
        self.register("Chi")
        self.assertIn("user_id=1", self.an.request(AN))
        b, chi = self.connect(), self.connect()
        self.assertIn("user_id=2", b.request(BINH))
        self.assertIn("user_id=3", chi.request(f"LOGIN|username=Chi|password={PASSWORD}"))
        self.assertEqual(self.an.request(SEND + r"|username=binh|message=  Chào \| Bình  "), PENDING)
        created = self.db.execute("SELECT created_at FROM friendships").fetchone()[0]
        self.assertEqual(b.read(), "101|PUSH_FRIEND_REQ|request_id=1|user_id=1|username=An_01"
                         r"|full_name=Nguyễn An|message=Chào \| Bình" f"|created_at={created}")
        accept = RESPOND + "|request_id=1|action=ACCEPT"
        self.assertEqual(chi.request(accept), "403|NOT_REQUEST_ADDRESSEE")
        self.assertEqual(b.request(accept), "200|OK|request_id=1|user_id=1|username=An_01"
                         "|full_name=Nguyễn An|online_status=ONLINE|last_seen=0")
        self.assertEqual(self.an.read(), "102|PUSH_FRIEND_ACC|request_id=1|user_id=2|username=Binh"
                         "|full_name=Nguyễn An|online_status=ONLINE")

        # Tạo dữ liệu sự kiện để kiểm tra cả hai chiều mời và một người ngoài.
        rows = [(1, 2, 1, 'INVITED'), (2, 1, 2, 'INVITED'), (3, 2, 1, 'ACCEPTED'),
                (4, 1, 2, 'REQUEST_PENDING'), (5, 2, 3, 'INVITED'), (6, 2, 1, 'INVITED')]
        self.db.executemany("INSERT INTO events(event_id,creator_id,title,location,start_time,end_time,"
                            "visibility,created_at,updated_at) VALUES(?,?,?,'Huế',2000000000,2000001800,"
                            "'PUBLIC',1,1)", [(eid, owner, f"Họp | {eid}") for eid, _, owner, _ in rows])
        self.db.executemany("INSERT INTO event_participants(event_id,user_id,invited_by,status,"
                            "role,created_at,updated_at) VALUES(?,?,?,?,'PARTICIPANT',1,1)", rows)
        self.db.execute("CREATE TRIGGER stop_revoke AFTER DELETE ON event_participants "
                        "BEGIN SELECT RAISE(ABORT, 'test'); END")
        self.assertEqual(self.an.request("UNFRIEND|user_id=2"), "500|INTERNAL_ERROR")
        self.assertEqual(self.db.execute("SELECT status FROM friendships").fetchall(), [('ACCEPTED',)])
        self.assertEqual(self.db.execute("SELECT count(*) FROM event_participants").fetchone(), (6,))
        self.assertEqual(b.request("PING"), "200|PONG")
        self.db.execute("DROP TRIGGER stop_revoke")
        self.assertEqual(self.an.request("UNFRIEND|user_id=2"), "200|OK|revoked_invitations=3")
        self.assertEqual(b.read(), "104|PUSH_FRIEND_REMOVED|user_id=1|username=An_01|full_name=Nguyễn An")
        self.assertCountEqual([b.read(), b.read()], [
            f"114|PUSH_INVITATION_REVOKED|event_id={eid}|title=Họp \\| {eid}|reason=UNFRIENDED"
            for eid in [1, 6]])
        self.assertEqual(self.db.execute("SELECT event_id,status FROM event_participants "
                                         "ORDER BY event_id").fetchall(),
                         [(3, "ACCEPTED"), (4, "REQUEST_PENDING"), (5, "INVITED")])
        self.assertEqual(self.an.request(FRIENDS), EMPTY)
        self.assertEqual(b.request(FRIENDS), EMPTY)
        self.assertEqual(chi.request("PING"), "200|PONG")

    def test_filter_sort_and_page(self):
        self.register()
        for name, full in [("A_1", "Trần Đạt"), ("Bbb", "Tên 100%"), ("Zed", "An Bình"),
                           ("Ddd", "Nguyễn An"), ("Eee", "Văn An"), ("Fff", "Trần An")]:
            self.db.execute("INSERT INTO users(username,full_name,salt,password_hash,pbkdf2_iterations,"
                            "created_at,updated_at) SELECT ?,?,salt,password_hash,pbkdf2_iterations,1,1"
                            " FROM users WHERE user_id=1", (name, full))
        self.assertIn("user_id=1", self.an.request(AN))
        for name in ("Zed", "Ddd"):
            self.assertIn(f"username={name}", self.connect().request(f"LOGIN|username={name}|password={PASSWORD}"))
        self.db.executemany("INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)"
                            " VALUES(?,?,?,?,1)", [(1, 2, 'ACCEPTED', 1), (3, 1, 'ACCEPTED', 1),
                                                  (1, 4, 'ACCEPTED', 1), (5, 1, 'ACCEPTED', 1),
                                                  (6, 1, 'PENDING', 2), (7, 1, 'PENDING', 2)])

        def check(command, total, page, size, expected):
            self.an.send(command, "PING")
            self.assertEqual(self.an.read(), f"200|OK|total={total}|page={page}|page_size={size}"
                                             f"|count={len(expected)}")
            for name in expected:
                line = self.an.read()
                self.assertTrue(line.startswith("ITEM|"), line)
                self.assertIn(f"|username={name}|", line)
                if command.startswith(FRIENDS):
                    status = "ONLINE" if name in ("Ddd", "Zed") else "OFFLINE"
                    self.assertTrue(line.endswith(f"|online_status={status}|last_seen=0"))
                self.assertNotIn("email=", line)
            self.assertEqual(self.an.read(), "200|PONG")

        check(FRIENDS, 4, 1, 20, ["Ddd", "Zed", "A_1", "Bbb"])
        check(FRIENDS + "|page=2|page_size=3", 4, 2, 3, ["Bbb"])
        check(FRIENDS + "|filter_status=ONLINE_ONLY|page_size=1|page=2", 2, 2, 1, ["Zed"])
        check(FRIENDS + "|keyword=  Bình ", 1, 1, 20, ["Zed"])
        check(FRIENDS + "|keyword=_", 1, 1, 20, ["A_1"])
        check(FRIENDS + "|keyword=%", 1, 1, 20, ["Bbb"])
        check(FRIENDS + "|keyword=zED|filter_status=ALL", 1, 1, 20, ["Zed"])
        check(REQUESTS, 2, 1, 20, ["Fff", "Eee"])
        check(REQUESTS + "|direction=INCOMING|page_size=1|page=2", 2, 2, 1, ["Eee"])
        for command, total in [(FRIENDS, 4), (REQUESTS, 2)]:
            check(command + "|page=9223372036854775807|page_size=50", total, 2**63 - 1, 50, [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
