FROM python:3.13-slim
WORKDIR /app
COPY pyproject.toml ./
RUN pip install --no-cache-dir paho-mqtt==2.2.0
COPY coldchain_sim ./coldchain_sim
RUN useradd -r -u 10001 sim
USER sim
ENTRYPOINT ["python", "-m", "coldchain_sim"]
