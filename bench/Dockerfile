FROM python:3.13-slim
RUN apt-get update && apt-get install -y --no-install-recommends iproute2 && rm -rf /var/lib/apt/lists/*
RUN pip install --no-cache-dir paho-mqtt==2.2.0 matplotlib==3.11.2
WORKDIR /bench
COPY bench.py .
ENTRYPOINT ["python", "bench.py"]
