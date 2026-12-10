"""Initialize the optional NEW broker using local credentials; never alters an existing broker."""
import socket
import subprocess
from configure import ROOT,load

def main():
    c,p=load()
    if c['broker_port']!=1883:raise ValueError('Optional Compose broker listens on 1883. Use your existing broker for another port.')
    try:
        with socket.create_connection(('127.0.0.1',1883),timeout=1):
            print('A service already listens on 1883. Keep using your existing broker; no changes made.');return
    except OSError:pass
    if any(ch in c['mqtt_username'] for ch in ':\r\n') or any(ch in p['mqtt_password'] for ch in ':\r\n'):
        raise ValueError('This optional password initializer requires credentials without colons/newlines.')
    # Credentials are passed through stdin, never command-line arguments or logs.
    script='umask 077; cat > /mosquitto/data/passwords.new && mosquitto_passwd -U /mosquitto/data/passwords.new && chown mosquitto:mosquitto /mosquitto/data/passwords.new && mv /mosquitto/data/passwords.new /mosquitto/data/passwords'
    command=['docker','compose','run','--rm','--no-deps','-T','--user','0','broker','sh','-c',script]
    result=subprocess.run(command,cwd=ROOT,input=c['mqtt_username']+':'+p['mqtt_password']+'\n',text=True)
    if result.returncode:raise ValueError('Broker initialization failed. Resolve Docker/network error above and retry.')
    subprocess.run(['docker','compose','up','-d','broker'],cwd=ROOT,check=True)
if __name__=='__main__':
    try:main()
    except (OSError,ValueError,subprocess.CalledProcessError) as e:print('Broker not started:',e);raise SystemExit(1)
