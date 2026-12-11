"""Mở cửa sổ GTK trên Xvfb và thao tác qua lõi mạng C với server TCP thật."""
from pathlib import Path
import subprocess
import sys
import time
import unittest

from test_accounts import BINH, ServerCase


def prepare_social_event(db):
    db.execute("UPDATE users SET full_name='Trần Bình' WHERE user_id=2")
    db.execute("UPDATE users SET full_name='Lê Chi' WHERE user_id=3")
    db.execute("INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)"
                    " VALUES(2,3,'ACCEPTED',1,1)")
    start = int(time.time()) + 7200
    db.execute("INSERT INTO events(creator_id,title,location,start_time,end_time,visibility,"
                    "created_at,updated_at) VALUES(1,'Đọc sách','Phòng B1',?,?,'PUBLIC',1,1)",
                    (start, start + 900))
    db.execute("INSERT INTO event_participants(event_id,user_id,role,status,created_at,updated_at)"
                    " VALUES(1,1,'ORGANIZER','ACCEPTED',1,1),(1,2,'PARTICIPANT','ACCEPTED',1,1)")


class Desktop(ServerCase):
    if __name__ == "__main__":
        server = Path(sys.argv.pop(1)).resolve()
        desktop = Path(sys.argv.pop(1)).resolve()

    def test_three_windows(self):
        self.register()
        self.register("Binh")
        self.register("Chi")
        prepare_social_event(self.db)
        subprocess.run([self.desktop, str(self.port), "social"], cwd=self.path, timeout=35, check=True)
        self.assertEqual(self.db.execute("SELECT full_name,email,bio FROM users WHERE user_id=1").fetchone(),
                         ("An Nguyễn", "an2@example.com", "Hà Nội\nChạy bộ | C"))
        self.assertEqual(self.db.execute("SELECT count(*) FROM friendships").fetchone(), (0,))
        self.assertEqual(self.db.execute("SELECT count(*) FROM events").fetchone(), (0,))

    def test_desktop(self):
        self.register()
        self.register("Binh")
        self.db.execute("UPDATE users SET full_name='Trần Bình' WHERE user_id=2")
        self.db.execute("INSERT INTO friendships(requester_id,addressee_id,status,message,created_at,updated_at)"
                        " VALUES(1,2,'ACCEPTED','',1,1)")
        self.assertIn("user_id=2", self.an.request(BINH))
        start = int(time.time()) + 7200
        for i in range(1, 14):
            response = self.an.request(f"CREATE_EVENT|title=Buổi {i}|location=Phòng B1"
                                       f"|start_time={start}|end_time={start+900}|visibility=PUBLIC")
            self.assertTrue(response.startswith("201|CREATED"), response)
        self.db.execute("INSERT INTO events(creator_id,title,location,start_time,end_time,visibility,"
                        "created_at,updated_at) VALUES(2,'Buổi cũ','Phòng B1',1000,2000,'PUBLIC',1,1)")
        self.db.execute("INSERT INTO event_participants(event_id,user_id,role,status,created_at,updated_at)"
                        " VALUES(14,2,'ORGANIZER','ACCEPTED',1,1)")
        subprocess.run([self.desktop, str(self.port)], cwd=self.path, timeout=35, check=True)
        self.assertEqual(self.db.execute("SELECT count(*) FROM events").fetchone(), (14,))
        self.assertEqual(self.db.execute("SELECT count(*) FROM users").fetchone(), (3,))


if __name__ == "__main__":
    unittest.main()
