"""Kiểm tra các chuyển trạng thái và thông báo trên nhiều kết nối TCP thật."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from threading import Barrier
import sys
import time
import unittest

from test_accounts import PASSWORD, ServerCase


INVITE = "INVITE_TO_EVENT|event_id=1"
RESPOND = "RESPOND_EVENT_INVITATION|event_id=1"
REQUEST = "REQUEST_JOIN_EVENT|event_id=1"
DECIDE = "DECIDE_JOIN_REQUEST|event_id=1"
EVENT = r"|event_id=1|title=Học \| TCP"
FULL = "409|EVENT_CAPACITY_REACHED"


class Participation(ServerCase):
    server = Path(sys.argv.pop(1)).resolve() if __name__ == "__main__" else None

    def setUp(self):
        super().setUp()
        self.binh, self.chi = self.connect(), self.connect()
        self.clients = (self.an, self.binh, self.chi)
        for i, (client, name) in enumerate(zip(self.clients, ("An_01", "Binh", "Chi")), 1):
            result = client.request(f"REGISTER|username={name}|password={PASSWORD}|full_name={name}")
            self.assertEqual(result, f"201|CREATED|user_id={i}")
            self.login(client, name)
        self.start = int(time.time()) + 3600
        event = self.an.request(r"CREATE_EVENT|title=Học \| TCP|location=Phòng B1|visibility=PUBLIC"
                                f"|start_time={self.start}|end_time={self.start + 900}")
        self.assertTrue(event.startswith("201|CREATED|event_id=1|"), event)

    def login(self, client, name):
        result = client.request(f"LOGIN|username={name}|password={PASSWORD}")
        self.assertTrue(result.startswith("200|OK|"), result)
        return result

    def invitation(self, inviter):
        name = "An_01" if inviter == 1 else "Binh"
        return (f"110|PUSH_EVENT_INVITE{EVENT}|start_time={self.start}|inviter_id={inviter}"
                f"|inviter_name={name}|pre_approved={int(inviter == 1)}")

    def check_matrix_pushes(self, action, old, inviter, status):
        if status == "INVITED":
            self.assertEqual(self.chi.read(), self.invitation(1 if action == "owner" else 2))
        elif action in ("owner", "approve", "deny"):
            self.assertEqual(self.chi.read(), f"112|PUSH_JOIN_DECIDED{EVENT}|result={status}")
        else:
            if old == "INVITED":
                result = "PENDING_APPROVAL" if status == "REQUEST_PENDING" else status
                self.assertEqual(self.clients[inviter - 1].read(),
                                 f"113|PUSH_INVITATION_RESPONDED{EVENT}|user_id=3|username=Chi"
                                 f"|full_name=Chi|result={result}")
            if status == "REQUEST_PENDING":
                message = r"Xin \| vào" if action == "join" else ""
                ref = "|referred_by=2" if old == "INVITED" else ""
                self.assertEqual(self.an.read(), f"111|PUSH_JOIN_REQ{EVENT}|requester_id=3"
                                 f"|username=Chi|full_name=Chi|message={message}{ref}")

    def test_public_transition_matrix(self):
        # Cố định hai người mời để thử độc lập từng ô của bảng ở FEATURE_SPEC, nhóm V.
        self.db.execute("INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)"
                        " VALUES(1,3,'ACCEPTED',1,1),(3,2,'ACCEPTED',1,1)")
        self.db.execute("INSERT INTO event_participants(event_id,user_id,role,status,created_at,updated_at)"
                        " VALUES(1,2,'PARTICIPANT','ACCEPTED',1,1)")
        actions = [
            ("owner", self.an, INVITE + "|username=chi"),
            ("member", self.binh, INVITE + "|user_id=3"),
            ("join", self.chi, REQUEST + r"|message= Xin \| vào "),
            ("accept", self.chi, RESPOND + "|action=ACCEPT"),
            ("decline", self.chi, RESPOND + "|action=REJECT"),
            ("approve", self.an, DECIDE + "|action=ACCEPT|username=CHI"),
            ("deny", self.an, DECIDE + "|user_id=3|action=REJECT"),
        ]
        invite, wait, yes = "INVITED", "REQUEST_PENDING", "ACCEPTED"
        no, denied = "DECLINED", "REJECTED"
        duplicate, pending = "409|INVITATION_PENDING", "409|JOIN_REQUEST_PENDING"
        rejected, joined = "409|JOIN_REQUEST_REJECTED", "409|ALREADY_MEMBER"
        missing, absent = "404|INVITATION_NOT_FOUND", "404|JOIN_REQUEST_NOT_FOUND"
        # Trạng thái cũ, người mời cũ, kết quả theo thứ tự bảy hành động trên.
        cases = [
            (None,   None, [invite, invite,    wait,     missing, missing, absent, absent]),
            (invite, 1,    [duplicate, duplicate, yes,   yes,     no,      absent, absent]),
            (invite, 2,    [invite, duplicate, wait,     wait,    no,      absent, absent]),
            (wait,   2,    [yes,    pending,   pending,  missing, missing, yes,    denied]),
            (yes,    1,    [joined, joined,    joined,   missing, missing, absent, absent]),
            (no,     1,    [invite, invite,    wait,     missing, missing, absent, absent]),
            (denied, 2,    [invite, rejected,  rejected, missing, missing, absent, absent]),
        ]
        query = ("SELECT status,invited_by,message,created_at,updated_at FROM event_participants"
                 " WHERE event_id=1 AND user_id=3")
        for old, inviter, outcomes in cases:
            for (action, client, command), expected in zip(actions, outcomes, strict=True):
                with self.subTest(old=old, inviter=inviter, action=action):
                    self.db.execute("DELETE FROM event_participants WHERE event_id=1 AND user_id=3")
                    if old:
                        self.db.execute("INSERT INTO event_participants(event_id,user_id,role,status,"
                                        "invited_by,created_at,updated_at) VALUES(1,3,'PARTICIPANT',?,?,1,2)",
                                        (old, inviter))
                    before = self.db.execute(query).fetchone()
                    reply = client.request(command)
                    after = self.db.execute(query).fetchone()
                    if expected.startswith("4"):
                        self.assertEqual(reply, expected)
                        self.assertEqual(after, before)
                    else:
                        created = expected == invite or (action == "join" and expected == wait)
                        code = "201|CREATED" if created else "200|OK"
                        target = "|user_id=3" if client != self.chi else ""
                        self.assertEqual(reply, f"{code}|event_id=1{target}|status={expected}")
                        by = inviter
                        if expected == invite:
                            by = 1 if action == "owner" else 2
                        elif action == "join" and old != invite:
                            by = None
                        msg = "Xin | vào" if action == "join" and expected == wait else ""
                        self.assertEqual(after[:3], (expected, by, msg))
                        self.assertEqual(after[3], 1 if old else after[4])
                        self.assertGreater(after[4], 2)
                        self.check_matrix_pushes(action, old, inviter, expected)
                    # Mọi thông báo thừa hoặc sai người nhận sẽ đứng trước PONG.
                    for peer in self.clients:
                        self.assertEqual(peer.request("PING"), "200|PONG")

    def befriend(self, sender, recipient, user_id):
        reply = sender.request(f"SEND_FRIEND_REQUEST|user_id={user_id}")
        self.assertTrue(reply.startswith("201|CREATED|"), reply)
        request_id = reply.split("|")[2]
        self.assertIn(f"101|PUSH_FRIEND_REQ|{request_id}|", recipient.read())
        self.assertIn(f"200|OK|{request_id}|", recipient.request(
            f"RESPOND_FRIEND_REQUEST|{request_id}|action=ACCEPT"))
        self.assertIn(f"102|PUSH_FRIEND_ACC|{request_id}|", sender.read())

    def test_referral_and_offline_recovery(self):
        self.befriend(self.binh, self.chi, 3)
        self.assertEqual(self.binh.request(REQUEST), "201|CREATED|event_id=1|status=REQUEST_PENDING")
        self.assertIn("111|PUSH_JOIN_REQ", self.an.read())
        self.assertEqual(self.an.request(DECIDE + "|user_id=2|action=ACCEPT"),
                         "200|OK|event_id=1|user_id=2|status=ACCEPTED")
        self.assertEqual(self.binh.read(), f"112|PUSH_JOIN_DECIDED{EVENT}|result=ACCEPTED")
        self.assertEqual(self.chi.request("LOGOUT"), "200|OK")
        self.assertIn("status=OFFLINE", self.binh.read())
        self.assertEqual(self.binh.request(INVITE + "|username=Chi"),
                         "201|CREATED|event_id=1|user_id=3|status=INVITED")
        self.assertIn("|pending_event_invitations=1|", self.login(self.chi, "Chi"))
        self.assertIn("status=ONLINE", self.binh.read())
        self.assertIn("total=1|", self.chi.request("GET_EVENTS|scope=INVITED"))
        self.assertIn("|my_relation=INVITED", self.chi.read())

        self.assertEqual(self.an.request("LOGOUT"), "200|OK")
        self.assertEqual(self.chi.request(RESPOND + "|action=ACCEPT"),
                         "200|OK|event_id=1|status=REQUEST_PENDING")
        self.assertIn("result=PENDING_APPROVAL", self.binh.read())
        self.assertIn("|pending_join_requests=1", self.login(self.an, "An_01"))
        self.assertIn("total=1|", self.an.request("GET_EVENT_MEMBERS|event_id=1|status=REQUEST_PENDING"))
        self.assertIn("|invited_by=2|message=", self.an.read())
        self.assertIn("total=1|", self.chi.request("GET_EVENTS|scope=REQUESTED"))
        self.assertIn("|my_relation=REQUEST_PENDING", self.chi.read())
        self.assertEqual(self.an.request(DECIDE + "|username=Chi|action=ACCEPT"),
                         "200|OK|event_id=1|user_id=3|status=ACCEPTED")
        self.assertEqual(self.chi.read(), f"112|PUSH_JOIN_DECIDED{EVENT}|result=ACCEPTED")
        self.assertIn("total=1|", self.chi.request("GET_EVENTS|scope=JOINED"))
        self.assertIn("|participant_count=2|", self.chi.read())
        self.assertEqual(self.binh.request("PING"), "200|PONG")

    def test_last_place_is_atomic(self):
        self.assertIn("|max_participants=1|", self.an.request("UPDATE_EVENT|event_id=1|max_participants=1"))
        for user, client in enumerate((self.binh, self.chi), 2):
            self.befriend(self.an, client, user)
            self.assertEqual(self.an.request(f"{INVITE}|user_id={user}"),
                             f"201|CREATED|event_id=1|user_id={user}|status=INVITED")
            self.assertEqual(client.read(), self.invitation(1))
        ready = Barrier(2, timeout=5)

        def claim(client, command):
            ready.wait()
            return client.request(command)

        with ThreadPoolExecutor(max_workers=2) as pool:
            first = pool.submit(claim, self.binh, RESPOND + "|action=ACCEPT")
            second = pool.submit(claim, self.chi, REQUEST)
            replies = [first.result(), second.result()]
        accepted = "200|OK|event_id=1|status=ACCEPTED"
        self.assertCountEqual(replies, [accepted, FULL])
        winner = replies.index(accepted) + 2
        self.assertIn(f"113|PUSH_INVITATION_RESPONDED{EVENT}|user_id={winner}|", self.an.read())
        self.assertIn("|participant_count=1|max_participants=1|", self.an.request("GET_EVENT_DETAIL|event_id=1"))
        statuses = self.db.execute("SELECT user_id,status FROM event_participants"
                                   " WHERE event_id=1 AND role='PARTICIPANT'").fetchall()
        self.assertCountEqual(statuses, [(winner, "ACCEPTED"), (5 - winner, "INVITED")])


if __name__ == "__main__":
    unittest.main(verbosity=2)
